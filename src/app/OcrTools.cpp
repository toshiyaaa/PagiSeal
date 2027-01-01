#include "app/OcrTools.h"

#include "core/pdf/HandReader.h"
#include "core/pdf/Pages.h"

#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/PageView.h"
#include "app/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QTableWidget>
#include <QVBoxLayout>

namespace pagiseal::app {

namespace {

class OcrTools {
    Q_DECLARE_TR_FUNCTIONS(OcrTools)
};


// 選んだ行のまわりの紙面
class LinePreview : public QWidget {
public:
    LinePreview() { setMinimumSize(420, 220); }
    QImage image;
    double scale = 1; // 1 pt あたりの画素数
    QRectF area;      // ページの座標

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), theme::colors().canvas);
        if (image.isNull())
            return;
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        // 行の幅に少し余裕を持たせて、まわりも見せる
        const double k = std::clamp(width() / (area.width() + 40), 0.5, 4.0);
        const QSizeF shown = QSizeF(size()) / k;
        const QRectF window(area.center().x() - shown.width() / 2, area.center().y() - shown.height() / 2, shown.width(), shown.height());
        p.scale(k, k);
        p.translate(-window.topLeft());
        p.drawImage(QRectF(0, 0, image.width() / scale, image.height() / scale), image);
        p.setPen(QPen(theme::light().seal, 1.5 / k));
        p.drawRect(area.adjusted(-2, -2, 2, 2));
    }
};

struct Line {
    int page = 0;
    size_t first = 0, count = 0; // words の範囲
    QString text;
    float confidence = 0; // 平均
    float lowest = 100;
    QRectF area;
    bool unsure() const { return confidence < 70 || lowest < 30; } // 見直してもらう
};

std::vector<Line> linesOf(const std::map<int, pdf::OcrPage>& pages)
{
    std::vector<Line> lines;
    for (const auto& [page, content] : pages)
        for (size_t i = 0; i < content.words.size(); ++i) {
            const pdf::OcrWord& w = content.words[i];
            const QRectF area(w.area.x0, w.area.y0, w.area.x1 - w.area.x0, w.area.y1 - w.area.y0);
            if (i == 0 || content.words[i - 1].line != w.line || lines.empty() || lines.back().page != page)
                lines.push_back({page, i, 0, {}, 0, 100, area});
            Line& l = lines.back();
            ++l.count;
            l.text += QString::fromStdString(w.text) + (w.spaceAfter ? QStringLiteral(" ") : QString());
            l.confidence += (w.confidence - l.confidence) / float(l.count);
            l.lowest = std::min(l.lowest, w.confidence);
            l.area = l.area.united(area);
        }
    for (Line& l : lines)
        l.text = l.text.trimmed();
    return lines;
}

} // namespace

std::filesystem::path ocrDataFolder()
{
    const QString here = QApplication::applicationDirPath();
    for (const QString& folder : {here + "/tessdata", here + "/../share/pagiseal/tessdata", QStringLiteral(PAGISEAL_TESSDATA_SOURCE)})
        if (QDir(folder).exists("jpn.traineddata"))
            return toPath(QDir(folder).absolutePath());
    return {};
}

std::shared_ptr<pdf::HandReader> handReader()
{
    const QString here = QApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QString name = "/onnxruntime.dll";
#else
    const QString name = "/../lib/libonnxruntime.so.1";
#endif
    QString data, runtime;
    for (const QString& folder : {here + "/handwriting", here + "/../share/pagiseal/handwriting", QStringLiteral(PAGISEAL_HANDWRITING_SOURCE)})
        if (data.isEmpty() && QDir(folder).exists("read.ort"))
            data = QDir(folder).absolutePath();
    for (const QString& file : {here + name, QStringLiteral(PAGISEAL_ONNXRUNTIME_SOURCE)})
        if (runtime.isEmpty() && QFileInfo(file).isFile())
            runtime = QFileInfo(file).canonicalFilePath();
    if (data.isEmpty() || runtime.isEmpty())
        return {};
    try {
        return std::make_shared<pdf::HandReader>(toPath(data), toPath(runtime));
    } catch (const std::exception& e) {
        qWarning("手書きの文字認識を使えません: %s", e.what());
        return {};
    }
}

bool reviewText(const ToolContext& tools, std::map<int, pdf::OcrPage>& pages, const std::map<int, int>& turns)
{
    const std::vector<Line> lines = linesOf(pages);
    ToolDialog dialog(tools.window, OcrTools::tr("読み取った文字の確認"), OcrTools::tr("この内容で PDF に入れる"));
    const int unsure = int(std::count_if(lines.begin(), lines.end(), [](const Line& l) { return l.unsure(); }));
    dialog.addNote(OcrTools::tr("%1 行を読み取りました。色の付いた %2 行は、間違っているかもしれません。文字をダブルクリックすると直せます。\n"
                                "文字は紙面には見えません。検索とコピーに使われます。").arg(lines.size()).arg(unsure));
    auto* only = new QCheckBox(OcrTools::tr("間違っているかもしれない行だけを表示"));
    dialog.body()->addWidget(only);
    auto* table = new QTableWidget(int(lines.size()), 3);
    table->setHorizontalHeaderLabels({OcrTools::tr("ページ"), OcrTools::tr("文字"), OcrTools::tr("確かさ")});
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setMinimumSize(640, 260);
    const QColor wash = theme::isDark() ? QColor(0x5A, 0x46, 0x18) : QColor(0xFF, 0xEE, 0xB8);
    for (int i = 0; i < int(lines.size()); ++i) {
        const Line& l = lines[size_t(i)];
        QTableWidgetItem* cells[] = {new QTableWidgetItem(QString::number(l.page + 1)), new QTableWidgetItem(l.text), new QTableWidgetItem(QStringLiteral("%1%").arg(int(l.confidence)))};
        for (int c = 0; c < 3; ++c) {
            if (c != 1)
                cells[c]->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            if (l.unsure())
                cells[c]->setBackground(wash);
            table->setItem(i, c, cells[c]);
        }
    }
    dialog.body()->addWidget(table, 1);
    auto* preview = new LinePreview;
    dialog.body()->addWidget(preview);
    int shown = -1;
    QObject::connect(table, &QTableWidget::currentCellChanged, &dialog, [&](int row) {
        if (row < 0 || row >= int(lines.size()))
            return;
        const Line& l = lines[size_t(row)];
        if (l.page != shown) {
            tools.tab->perform([&, page = l.page](pdf::Document& d) {
                const pdf::Image image = d.render(page, 144);
                preview->image = QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).copy();
            });
            if (const auto turn = turns.find(l.page); turn != turns.end())
                preview->image = preview->image.transformed(QTransform().rotate(turn->second));
            shown = l.page;
            preview->scale = 2;
        }
        preview->area = l.area;
        preview->update();
    });
    QObject::connect(only, &QCheckBox::toggled, &dialog, [&](bool on) {
        for (int i = 0; i < int(lines.size()); ++i)
            table->setRowHidden(i, on && !lines[size_t(i)].unsure());
    });
    if (!lines.empty())
        table->setCurrentCell(0, 1);
    if (!dialog.run())
        return false;
    // 直した行は、行全体を 1 つのまとまりにする。後ろから入れ替えて、番号がずれないようにする
    for (int i = int(lines.size()) - 1; i >= 0; --i) {
        const Line& l = lines[size_t(i)];
        const QString text = table->item(i, 1)->text().trimmed();
        if (text == l.text)
            continue;
        auto& words = pages[l.page].words;
        pdf::OcrWord word = words[l.first];
        word.text = text.toStdString();
        word.area = {float(l.area.left()), float(l.area.top()), float(l.area.right()), float(l.area.bottom())};
        word.confidence = 100;
        words.erase(words.begin() + std::ptrdiff_t(l.first), words.begin() + std::ptrdiff_t(l.first + l.count));
        if (!text.isEmpty())
            words.insert(words.begin() + std::ptrdiff_t(l.first), word);
    }
    return true;
}

void recognizeText(const ToolContext& tools)
{
    const QString title = OcrTools::tr("文字認識（OCR）");
    const std::filesystem::path data = ocrDataFolder();
    if (data.empty()) {
        showInfo(tools.window, title, OcrTools::tr("文字認識のデータが見つかりません。アプリを入れ直してください"));
        return;
    }
    const int count = tools.tab->view()->pageCount();
    ToolDialog dialog(tools.window, title, OcrTools::tr("読み取る"));
    dialog.addPages(QStringLiteral("1-%1").arg(count), count);
    auto* skip = new QCheckBox(OcrTools::tr("すでに文字のあるページは飛ばす"));
    skip->setChecked(true);
    dialog.rows()->addRow(QString(), skip);
    auto* language = new QComboBox;
    language->addItems({OcrTools::tr("日本語（英数字を含む）"), OcrTools::tr("英語だけ")});
    dialog.rows()->addRow(OcrTools::tr("言語"), language);
    auto* style = new QComboBox; // pdf::OcrStyle の順
    style->addItems({OcrTools::tr("自動（印刷と手書き）"), OcrTools::tr("印刷された文字だけ（速い）"), OcrTools::tr("手書きの文字だけ")});
    dialog.rows()->addRow(OcrTools::tr("文字の種類"), style);
    auto* direction = new QComboBox;
    direction->addItems({OcrTools::tr("自動"), OcrTools::tr("横書き"), OcrTools::tr("縦書き")});
    dialog.rows()->addRow(OcrTools::tr("文字の向き"), direction);
    QObject::connect(language, &QComboBox::currentIndexChanged, direction, [direction](int i) { direction->setEnabled(i == 0); });
    auto* deskew = new QCheckBox(OcrTools::tr("紙の傾きを補正して読む（紙面の見た目は変わりません）"));
    deskew->setChecked(true);
    dialog.rows()->addRow(QString(), deskew);
    auto* clean = new QCheckBox(OcrTools::tr("影・薄い文字・汚れを補正して読む（紙面の見た目は変わりません）"));
    clean->setChecked(true);
    dialog.rows()->addRow(QString(), clean);
    auto* upright = new QCheckBox(OcrTools::tr("横や逆さのページは、正しい向きに回す"));
    upright->setChecked(true);
    dialog.rows()->addRow(QString(), upright);
    auto* review = new QCheckBox(OcrTools::tr("PDF に入れる前に、読み取った文字を確かめる"));
    review->setChecked(true);
    dialog.rows()->addRow(QString(), review);
    dialog.addNote(OcrTools::tr("紙をスキャンした PDF を、検索とコピーができるようにします。すべてこの PC の中で処理し、外には送りません。\n1 ページに数秒〜十数秒かかります。手書きは、ていねいに書いた文字ほど正しく読めます。"));
    if (!dialog.run())
        return;

    std::map<int, pdf::OcrPage> result;
    const std::vector<int> pages = dialog.pages();
    pdf::OcrOptions options;
    options.data = data;
    options.japanese = language->currentIndex() == 0;
    options.direction = pdf::OcrDirection(direction->currentIndex());
    options.style = pdf::OcrStyle(style->currentIndex());
    options.deskew = deskew->isChecked();
    options.clean = clean->isChecked();
    int skipped = 0;
    std::map<int, int> turns; // 向きを直すページと、回す角度
    if (!runWithCopy(tools, title, OcrTools::tr("文字を読み取っています…"), int(pages.size()) * 100, [&, skipPages = skip->isChecked(), turnPages = upright->isChecked()](pdf::Document& d, TaskProgress& progress) {
            if (options.style != pdf::OcrStyle::Printed)
                options.hand = handReader(); // 読み込みに少しかかるので、裏で行う
            if (!options.hand && options.style == pdf::OcrStyle::Handwritten)
                throw std::runtime_error("手書きの文字を読む部品が見つかりません。アプリを入れ直してください");
            for (size_t i = 0; i < pages.size(); ++i) {
                if (!progress.step(int(i) * 100))
                    return;
                if (skipPages && QString::fromStdString(d.pageText(pages[i])).simplified().size() > 5) {
                    ++skipped;
                    continue;
                }
                pdf::OcrPage page = pdf::recognize(d, pages[i], options, [&](int percent) { return progress.step(int(i) * 100 + percent); });
                // うまく読めないページは、向きが違うとみなして回してみる。紙面は写しなので、回しても元には影響しない
                if (turnPages && page.confidence() < 60 && progress.step(int(i) * 100 + 99)) {
                    int turned = 0;
                    for (int k = 1; k < 4; ++k) {
                        pdf::rotatePages(d, {pages[i]}, 90);
                        pdf::OcrPage other = pdf::recognize(d, pages[i], options, [&](int) { return progress.step(int(i) * 100 + 99); });
                        if (other.confidence() > std::max(60.f, page.confidence() + 10)) {
                            page = std::move(other);
                            turned = k * 90;
                        }
                    }
                    if (turned)
                        turns[pages[i]] = turned;
                }
                if (!page.words.empty())
                    result[pages[i]] = std::move(page);
            }
        }))
        return;
    if (result.empty()) {
        showInfo(tools.window, title, skipped == int(pages.size()) ? OcrTools::tr("選んだページには、すでに文字があります") : OcrTools::tr("文字を読み取れませんでした"));
        return;
    }
    if (review->isChecked() && !reviewText(tools, result, turns))
        return;
    tools.tab->worker()->edit([result, turns](pdf::Document& d) {
        d.operation("文字認識", [&] {
            for (const auto& [page, degrees] : turns)
                pdf::rotatePages(d, {page}, degrees);
            pdf::addRecognizedText(d, result, similarFont(false, false));
        });
    });
}

} // namespace pagiseal::app
