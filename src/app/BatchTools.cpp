#include "app/BatchTools.h"

#include "app/ConvertTools.h"
#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/OcrTools.h"
#include "app/PageDialogs.h"
#include "app/StampLibrary.h"
#include "core/pdf/Attachments.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>

#include <numeric>

namespace pagiseal::app {

namespace {
class BatchTools {
    Q_DECLARE_TR_FUNCTIONS(BatchTools)
};

// 印鑑を押す設定
struct Sealing {
    stamp::StampTemplate stamp;
    bool everyPage = false;
    int corner = 1; // 0 左上、1 右上、2 左下、3 右下
    double margin = 10;
};

std::optional<Sealing> askSealing(const ToolContext& tools)
{
    ToolDialog dialog(tools.window, BatchTools::tr("印鑑を押す"), BatchTools::tr("決定"));
    auto* which = new QComboBox;
    for (const stamp::StampTemplate& s : tools.stamps->all())
        which->addItem(s.name, s.id);
    auto* pages = new QComboBox;
    pages->addItems({BatchTools::tr("最初のページだけ"), BatchTools::tr("すべてのページ")});
    auto* corner = new QComboBox;
    corner->addItems({BatchTools::tr("左上"), BatchTools::tr("右上"), BatchTools::tr("左下"), BatchTools::tr("右下")});
    corner->setCurrentIndex(1);
    auto* margin = new QDoubleSpinBox;
    margin->setRange(0, 200);
    margin->setValue(10);
    margin->setSuffix(" mm");
    dialog.rows()->addRow(BatchTools::tr("印鑑"), which);
    dialog.rows()->addRow(BatchTools::tr("ページ"), pages);
    dialog.rows()->addRow(BatchTools::tr("場所"), corner);
    dialog.rows()->addRow(BatchTools::tr("端からの距離"), margin);
    if (!dialog.run())
        return std::nullopt;
    const auto stamp = tools.stamps->find(which->currentData().toString());
    if (!stamp)
        return std::nullopt;
    return Sealing{*stamp, pages->currentIndex() == 1, corner->currentIndex(), margin->value()};
}

void seal(pdf::Document& d, const Sealing& s, const stamp::StampValues& values, const QString& author)
{
    const auto sizes = d.pageSizes();
    for (int p = 0; p < (s.everyPage ? d.pageCount() : 1); ++p) {
        stamp::MarkSpec spec;
        spec.type = pdf::MarkType::Stamp;
        spec.stamp = s.stamp;
        spec.values = values;
        spec.author = author;
        spec.size = QSizeF(s.stamp.width, s.stamp.height) * stamp::kPointsPerMm;
        const double m = s.margin * stamp::kPointsPerMm, w = sizes[size_t(p)].width, h = sizes[size_t(p)].height;
        spec.center = {s.corner % 2 ? w - m - spec.size.width() / 2 : m + spec.size.width() / 2, s.corner >= 2 ? h - m - spec.size.height() / 2 : m + spec.size.height() / 2};
        pdf::addMark(d, p, spec.build());
    }
}

} // namespace

void processMany(const ToolContext& tools)
{
    const QString title = BatchTools::tr("複数の PDF をまとめて処理");
    enum Kind { Seal, Small, Protect, Number, Watermark, Ocr, Archive, Word, Excel, PowerPoint, Csv, Text, Png, Jpeg, Tiff };
    const std::tuple<QString, QString, QString> kinds[] = {
        {BatchTools::tr("印鑑を押す"), BatchTools::tr("_押印"), ".pdf"},
        {BatchTools::tr("サイズを小さくする"), BatchTools::tr("_軽量"), ".pdf"},
        {BatchTools::tr("パスワードを付ける"), BatchTools::tr("_保護"), ".pdf"},
        {BatchTools::tr("ページ番号・日付を入れる"), BatchTools::tr("_番号"), ".pdf"},
        {BatchTools::tr("透かしを入れる"), BatchTools::tr("_透かし"), ".pdf"},
        {BatchTools::tr("文字認識（OCR）"), BatchTools::tr("_文字認識"), ".pdf"},
        {BatchTools::tr("長期保存用（PDF/A）にする"), "_PDFA", ".pdf"},
        {BatchTools::tr("Word 文書に変換"), {}, ".docx"},
        {BatchTools::tr("Excel ブックに変換"), {}, ".xlsx"},
        {BatchTools::tr("PowerPoint に変換"), {}, ".pptx"},
        {BatchTools::tr("表を CSV に"), {}, ".csv"},
        {BatchTools::tr("文字をテキストに"), {}, ".txt"},
        {BatchTools::tr("画像（PNG）に"), {}, ".png"},
        {BatchTools::tr("画像（JPEG）に"), {}, ".jpg"},
        {BatchTools::tr("画像（TIFF）に"), {}, ".tiff"}};
    ToolDialog dialog(tools.window, title, BatchTools::tr("次へ"));
    auto* action = new QComboBox;
    for (const auto& [name, suffix, extension] : kinds)
        action->addItem(name);
    dialog.rows()->addRow(BatchTools::tr("すること"), action);
    auto* list = new QListWidget;
    list->setMinimumSize(520, 240);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    dialog.body()->addWidget(list, 1);
    auto* row = new QHBoxLayout;
    auto *add = new QPushButton(BatchTools::tr("PDF を追加…")), *remove = new QPushButton(BatchTools::tr("外す"));
    for (QPushButton* b : {add, remove}) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    row->addStretch();
    dialog.body()->addLayout(row);
    dialog.addNote(BatchTools::tr("元の PDF は変えずに、選んだフォルダに新しいファイルを作ります。パスワードが必要な PDF は飛ばします。"));
    const auto choose = [&] {
        for (const QString& f : QFileDialog::getOpenFileNames(&dialog, title, {}, BatchTools::tr("PDF ファイル (*.pdf)"))) {
            auto* item = new QListWidgetItem(QFileInfo(f).fileName(), list);
            item->setToolTip(QDir::toNativeSeparators(f));
            item->setData(Qt::UserRole, f);
        }
    };
    QObject::connect(add, &QPushButton::clicked, &dialog, choose);
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] { qDeleteAll(list->selectedItems()); });
    dialog.check = [&] {
        if (list->count() == 0)
            choose();
        return list->count() > 0;
    };
    if (!dialog.run())
        return;
    QStringList files;
    for (int i = 0; i < list->count(); ++i)
        files << list->item(i)->data(Qt::UserRole).toString();
    const Kind kind = Kind(action->currentIndex());

    // それぞれの設定
    std::optional<Sealing> sealing;
    std::optional<pdf::SaveOptions> saving;
    std::optional<Overlay> overlay;
    pdf::OcrOptions ocr;
    if (kind == Seal) {
        sealing = askSealing(tools);
    } else if (kind == Small) {
        saving = askCompression(tools.window);
    } else if (kind == Protect) {
        saving = askProtection(tools.window);
    } else if (kind == Number || kind == Watermark) {
        PageSample sample;
        try {
            const std::unique_ptr<pdf::Context> context = tools.context.clone();
            pdf::Document d(*context, toPath(files[0]));
            const pdf::Image image = d.render(0, 72);
            sample = {QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).copy(), d.pageSizes()[0], 0, d.pageCount(), QFileInfo(files[0]).completeBaseName(),
                      d.pageCount() > 1 ? QStringLiteral("1-%1").arg(d.pageCount()) : QStringLiteral("1")};
        } catch (const std::exception& e) {
            QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
            return;
        }
        overlay = kind == Number ? askPageNumbers(tools.window, sample) : askWatermark(tools.window, sample);
    } else if (kind == Ocr) {
        ocr.data = ocrDataFolder();
    }
    if ((kind == Seal && !sealing) || ((kind == Small || kind == Protect) && !saving) || ((kind == Number || kind == Watermark) && !overlay))
        return;
    const QString folder = QFileDialog::getExistingDirectory(tools.window, BatchTools::tr("保存するフォルダ"), QFileInfo(files[0]).absolutePath());
    if (folder.isEmpty())
        return;

    const auto& [name, suffix, extension] = kinds[kind];
    const StampLibrary::Profile profile = StampLibrary::profile();
    QStringList problems;
    int done = 0;
    const auto process = [&, suffix = suffix, extension = extension](pdf::Context& context, TaskProgress& progress) {
        int serial = sealing ? StampLibrary::nextSerial(sealing->stamp.id) : 1;
        for (qsizetype i = 0; i < files.size(); ++i) {
            if (!progress.step(int(i) * 100))
                return;
            const QString base = QFileInfo(files[i]).completeBaseName();
            QString output;
            for (int n = 1; output.isEmpty() || QFile::exists(output); ++n) // 上書きしない
                output = folder + '/' + base + suffix + (n > 1 ? QStringLiteral("_%1").arg(n) : QString()) + extension;
            try {
                pdf::Document d(context, toPath(files[i]));
                std::vector<int> pages(size_t(d.pageCount()));
                std::iota(pages.begin(), pages.end(), 0);
                const auto step = [&](int page) { return progress.step(int(i) * 100 + page * 100 / std::max(1, d.pageCount())); };
                if (d.hasSignature() && extension == ".pdf" && kind != Archive)
                    throw std::runtime_error(BatchTools::tr("電子署名があるため、飛ばしました").toStdString());
                switch (kind) {
                case Seal: {
                    const stamp::StampValues values{QDateTime::currentDateTime(), profile.name, profile.department, profile.company, base, serial};
                    seal(d, *sealing, values, profile.name);
                    d.saveAs(toPath(output));
                    ++serial;
                    break;
                }
                case Small:
                case Protect: d.exportTo(toPath(output), *saving); break;
                case Number:
                case Watermark: {
                    const auto sizes = d.pageSizes();
                    for (const int p : pages)
                        if (const auto spec = overlay->make(p, sizes[size_t(p)]))
                            pdf::drawOnPage(d, p, spec->build(), overlay->behind);
                    d.saveAs(toPath(output));
                    break;
                }
                case Ocr: {
                    std::map<int, pdf::OcrPage> result;
                    for (const int p : pages) {
                        if (QString::fromStdString(d.pageText(p)).simplified().size() > 5)
                            continue;
                        pdf::OcrPage page = pdf::recognize(d, p, ocr, [&](int) { return step(p); });
                        if (progress.cancelled())
                            return;
                        if (!page.words.empty())
                            result[p] = std::move(page);
                    }
                    if (!result.empty())
                        pdf::addRecognizedText(d, result, similarFont(false, false));
                    d.saveAs(toPath(output));
                    break;
                }
                case Archive:
                    for (const std::string& p : pdf::writeArchive(d, toPath(output)))
                        problems << QStringLiteral("%1：%2").arg(QFileInfo(files[i]).fileName(), QString::fromStdString(p));
                    break;
                case Word: pdf::convertDocument(d, pages, pdf::ConvertFormat::Word, toPath(output), step); break;
                case Excel: pdf::convertDocument(d, pages, pdf::ConvertFormat::Excel, toPath(output), step); break;
                case PowerPoint: pdf::convertDocument(d, pages, pdf::ConvertFormat::PowerPoint, toPath(output), step); break;
                case Csv: pdf::convertDocument(d, pages, pdf::ConvertFormat::Csv, toPath(output), step); break;
                case Text: pdf::convertDocument(d, pages, pdf::ConvertFormat::Text, toPath(output), step); break;
                case Png: writeImages(d, pages, ImageFormat::Png, 200, output, step); break;
                case Jpeg: writeImages(d, pages, ImageFormat::Jpeg, 200, output, step); break;
                case Tiff: writeImages(d, pages, ImageFormat::Tiff, 200, output, step); break;
                }
                ++done;
            } catch (const pdf::PasswordError&) {
                problems << BatchTools::tr("%1：パスワードが必要なため、飛ばしました").arg(QFileInfo(files[i]).fileName());
            } catch (const std::exception& e) {
                problems << QStringLiteral("%1：%2").arg(QFileInfo(files[i]).fileName(), QString::fromUtf8(e.what()));
            }
        }
    };
    const bool finished = runInBackground(tools.window, tools.context, title, BatchTools::tr("処理しています…"), int(files.size()) * 100, process);
    if (sealing && done > 0 && sealing->stamp.uses("serial"))
        StampLibrary::setNextSerial(sealing->stamp.id, StampLibrary::nextSerial(sealing->stamp.id) + done);
    QString summary = (finished ? BatchTools::tr("%1 個のうち %2 個を処理しました。") : BatchTools::tr("中止しました。%1 個のうち %2 個は処理が終わっています。")).arg(files.size()).arg(done);
    summary += u'\n' + QDir::toNativeSeparators(folder);
    if (!problems.isEmpty())
        summary += "\n\n" + problems.mid(0, 15).join(u'\n') + (problems.size() > 15 ? QStringLiteral("\n…") : QString());
    showInfo(tools.window, title, summary);
}

} // namespace pagiseal::app
