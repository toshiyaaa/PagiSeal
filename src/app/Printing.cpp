#include "app/Printing.h"

#include "app/DocumentTab.h"
#include "app/PageRange.h"
#include "app/PageView.h"
#include "app/Setup.h"
#include "core/pdf/Marks.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPrintDialog>
#include <QPrinter>
#include <QProgressDialog>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>

namespace pagiseal::app {

namespace {

constexpr int kMaxDpi = 600;
constexpr int kBandRows = 1024; // メモリーを使いすぎないよう、横長の帯に分けて描く

class Printing {
    Q_DECLARE_TR_FUNCTIONS(Printing)
};

// 縦長のページを、縦長の紙に並べるときの列と行。2・6・8 枚は紙を横にして使う
std::pair<int, int> gridOf(int count, bool landscapePages)
{
    int columns = 1, rows = 1;
    switch (count) {
    case 2: columns = 2; break;
    case 4: columns = rows = 2; break;
    case 6: columns = 3; rows = 2; break;
    case 8: columns = 4; rows = 2; break;
    case 9: columns = rows = 3; break;
    case 16: columns = rows = 4; break;
    default: break;
    }
    return landscapePages ? std::pair{rows, columns} : std::pair{columns, rows};
}

bool turnsPaper(const PrintSetup& setup)
{
    return setup.layout == PrintSetup::Layout::Booklet
        || (setup.layout == PrintSetup::Layout::Many && (setup.perSheet == 2 || setup.perSheet == 6 || setup.perSheet == 8));
}

// ページ全体が whole に収まる大きさで、clip の中だけを描く
void drawPage(QPainter& painter, const pdf::Document& document, int page, const pdf::PageSize& size, int rotation, const QRectF& whole,
              const QRectF& clip, double dpi, const std::atomic<bool>& cancelled)
{
    const double finer = std::min(1.0, kMaxDpi / dpi); // 描く細かさ ÷ 紙の細かさ
    const double wide = rotation % 180 ? size.height : size.width;
    const double scale = whole.width() / wide * finer;
    const QRectF seen = whole.intersected(clip);
    if (seen.isEmpty())
        return;
    const QRect pixels = QRectF((seen.topLeft() - whole.topLeft()) * finer, seen.size() * finer).toAlignedRect();
    painter.save();
    painter.setClipRect(clip);
    for (int y = pixels.top(); y <= pixels.bottom() && !cancelled; y += kBandRows) {
        QImage band(pixels.width(), std::min(kBandRows, pixels.bottom() + 1 - y), QImage::Format_RGB888);
        if (band.isNull())
            throw std::runtime_error(Printing::tr("印刷用のメモリーが足りません").toStdString());
        document.renderArea(page, {float(scale), rotation, pixels.x(), y, band.width(), band.height()}, band.bits(), int(band.bytesPerLine()));
        painter.drawImage(QRectF(whole.topLeft() + QPointF(pixels.x(), y) / finer, QSizeF(band.size()) / finer), band);
    }
    painter.restore();
}

// 印刷しない書き込みを、写しから取り除く
void removeMarks(pdf::Document& document, PrintMarks keep)
{
    if (keep == PrintMarks::All)
        return;
    document.operation("印刷の準備", [&] {
        const int count = document.pageCount();
        for (int page = 0; page < count; ++page)
            for (const pdf::MarkInfo& mark : pdf::listMarks(document, page))
                if (mark.replyTo == 0 && (keep == PrintMarks::None || mark.type == pdf::MarkType::Note))
                    pdf::deleteMark(document, page, mark.id);
    });
}

// 印刷の仕上がりの見本。A4 の紙とみなして描く
class Preview : public QWidget {
public:
    explicit Preview(const pdf::Document& document) : m_document(document)
    {
        setMinimumSize(300, 340);
        setAccessibleName(Printing::tr("仕上がりの見本"));
    }
    void show(const PrintSetup& setup, const PrintSheet& sheet)
    {
        m_setup = setup;
        m_sheet = sheet;
        m_image = {};
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QSizeF paper(210, 297);
        if (!m_sheet.empty() && m_sheet[0].page >= 0 && m_setup.layout == PrintSetup::Layout::Single) {
            const pdf::PageSize s = m_document.pageSizes()[size_t(m_sheet[0].page)];
            if (s.width > s.height)
                paper.transpose(); // 実際は紙に合わせて回す。見本では読める向きで見せる
        } else if (!m_setup.pages.empty() && wantsLandscape(m_setup, m_document.pageSizes()[size_t(m_setup.pages[0])])) {
            paper.transpose();
        }
        const QSizeF size = paper.scaled(QSizeF(this->size()) - QSizeF(8, 8), Qt::KeepAspectRatio);
        const double ratio = devicePixelRatioF();
        if (m_image.isNull() || m_image.size() != (size * ratio).toSize()) {
            m_image = QImage((size * ratio).toSize(), QImage::Format_RGB32);
            m_image.fill(Qt::white);
            QPainter p(&m_image);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            const std::atomic<bool> never = false;
            const double dpi = m_image.width() / (paper.width() / 25.4);
            const double margin = 4 / 25.4 * dpi; // プリンターの余白のおよその値
            try {
                if (!m_sheet.empty())
                    drawSheet(p, m_document, m_setup, m_sheet, QRectF(m_image.rect()).adjusted(margin, margin, -margin, -margin), dpi, never);
            } catch (const std::exception&) {
                // 見本を描けないページは、白いまま見せる
            }
        }
        QPainter p(this);
        const QRectF at(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
        p.drawImage(at, m_image);
        p.setPen(QPen(palette().color(QPalette::Mid), 1));
        p.drawRect(at);
    }

private:
    const pdf::Document& m_document;
    PrintSetup m_setup;
    PrintSheet m_sheet;
    QImage m_image;
};

struct Chosen {
    PrintSetup setup;
    PrintMarks marks = PrintMarks::All;
};

std::optional<Chosen> askSetup(const ToolContext& tools, const pdf::Document& document)
{
    using Layout = PrintSetup::Layout;
    QSettings settings;
    const int count = document.pageCount();
    ToolDialog dialog(tools.window, Printing::tr("印刷"), Printing::tr("プリンターを選ぶ…"));
    // 左に設定、右に見本
    auto* columns = new QHBoxLayout;
    auto* left = new QFormLayout;
    auto* right = new QVBoxLayout;
    columns->addLayout(left, 1);
    columns->addLayout(right, 1);
    dialog.body()->addLayout(columns, 1);
    auto* pageText = new QComboBox;
    pageText->setEditable(true);
    const int current = tools.tab->view()->currentPage() + 1;
    pageText->addItems({QStringLiteral("1-%1").arg(count), QString::number(current)});
    pageText->setToolTip(Printing::tr("例：1-3, 5, 8-（全 %1 ページ）").arg(count));
    left->addRow(Printing::tr("対象のページ"), pageText);
    auto* layout = new QComboBox;
    layout->addItem(Printing::tr("1 枚に 1 ページ"), 1);
    for (const int n : {2, 4, 6, 8, 9, 16})
        layout->addItem(Printing::tr("1 枚に %1 ページ").arg(n), n);
    layout->addItem(Printing::tr("小冊子（両面で印刷し、二つ折り）"), 100);
    layout->addItem(Printing::tr("ポスター（1 ページを何枚かに分ける）"), 200);
    left->addRow(Printing::tr("並べ方"), layout);
    auto* size = new QComboBox;
    size->addItems({Printing::tr("用紙に収まるように調整"), Printing::tr("実際の大きさ")});
    size->setCurrentIndex(std::clamp(settings.value("print/size", 0).toInt(), 0, 1));
    left->addRow(Printing::tr("大きさ"), size);
    auto* rightToLeft = new QCheckBox(Printing::tr("右から並べる（縦書きの文書・右とじ）"));
    left->addRow(QString(), rightToLeft);
    auto* frame = new QCheckBox(Printing::tr("ページの枠を描く"));
    left->addRow(QString(), frame);
    auto* across = new QSpinBox;
    auto* down = new QSpinBox;
    for (QSpinBox* box : {across, down}) {
        box->setRange(1, 10);
        box->setValue(2);
        box->setSuffix(Printing::tr(" 枚"));
    }
    left->addRow(Printing::tr("横の枚数"), across);
    left->addRow(Printing::tr("縦の枚数"), down);
    auto* overlap = new QDoubleSpinBox;
    overlap->setRange(0, 50);
    overlap->setDecimals(0);
    overlap->setValue(10);
    overlap->setSuffix(" mm");
    left->addRow(Printing::tr("のりしろ"), overlap);
    auto* marks = new QComboBox;
    marks->addItems({Printing::tr("印刷する"), Printing::tr("ふせんだけ印刷しない"), Printing::tr("印刷しない（印鑑も消えます）")});
    left->addRow(Printing::tr("書き込み"), marks);

    auto* preview = new Preview(document);
    right->addWidget(preview, 1);
    auto* steps = new QHBoxLayout;
    auto* previous = new QToolButton;
    auto* next = new QToolButton;
    auto* position = new QLabel;
    position->setAlignment(Qt::AlignCenter);
    previous->setArrowType(Qt::LeftArrow);
    previous->setAccessibleName(Printing::tr("前の紙"));
    next->setArrowType(Qt::RightArrow);
    next->setAccessibleName(Printing::tr("次の紙"));
    steps->addWidget(previous);
    steps->addWidget(position, 1);
    steps->addWidget(next);
    right->addLayout(steps);

    Chosen chosen;
    int shown = 0;
    const auto read = [&] {
        PrintSetup& s = chosen.setup;
        s = {};
        s.pages = parsePages(pageText->currentText(), count).value_or(std::vector<int>());
        const int kind = layout->currentData().toInt();
        s.layout = kind == 1 ? Layout::Single : kind == 100 ? Layout::Booklet : kind == 200 ? Layout::Poster : Layout::Many;
        s.perSheet = s.layout == Layout::Many ? kind : 1;
        s.size = PrintSize(size->currentIndex());
        s.rightToLeft = rightToLeft->isChecked();
        s.frame = frame->isChecked();
        s.columns = across->value();
        s.rows = down->value();
        s.overlap = overlap->value();
        chosen.marks = PrintMarks(marks->currentIndex());
    };
    const auto refresh = [&] {
        read();
        const PrintSetup& s = chosen.setup;
        const bool several = s.layout == Layout::Many || s.layout == Layout::Booklet, poster = s.layout == Layout::Poster;
        left->setRowVisible(size, s.layout == Layout::Single);
        left->setRowVisible(rightToLeft, several);
        left->setRowVisible(frame, s.layout == Layout::Many);
        for (QWidget* w : std::initializer_list<QWidget*>{across, down, overlap})
            left->setRowVisible(w, poster);
        const std::vector<PrintSheet> sheets = planSheets(s);
        shown = std::clamp(shown, 0, std::max(0, int(sheets.size()) - 1));
        preview->show(s, sheets.empty() ? PrintSheet() : sheets[size_t(shown)]);
        position->setText(sheets.empty() ? Printing::tr("対象のページを読み取れません")
                          : s.layout == Layout::Booklet ? Printing::tr("%1 / %2 面（紙は %3 枚）").arg(shown + 1).arg(sheets.size()).arg(sheets.size() / 2)
                                                        : Printing::tr("%1 / %2 枚").arg(shown + 1).arg(sheets.size()));
        previous->setEnabled(shown > 0);
        next->setEnabled(shown + 1 < int(sheets.size()));
    };
    for (QComboBox* box : {layout, size, marks})
        QObject::connect(box, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(pageText, &QComboBox::currentTextChanged, &dialog, refresh);
    for (QCheckBox* box : {rightToLeft, frame})
        QObject::connect(box, &QCheckBox::toggled, &dialog, refresh);
    for (QSpinBox* box : {across, down})
        QObject::connect(box, &QSpinBox::valueChanged, &dialog, refresh);
    QObject::connect(overlap, &QDoubleSpinBox::valueChanged, &dialog, refresh);
    QObject::connect(previous, &QToolButton::clicked, &dialog, [&] { --shown; refresh(); });
    QObject::connect(next, &QToolButton::clicked, &dialog, [&] { ++shown; refresh(); });
    dialog.check = [&] {
        read();
        if (!chosen.setup.pages.empty())
            return true;
        showInfo(&dialog, Printing::tr("印刷"), Printing::tr("対象のページを読み取れません。例：1-3, 5, 8-"));
        return false;
    };
    refresh();
    if (!dialog.run())
        return std::nullopt;
    settings.setValue("print/size", size->currentIndex());
    return chosen;
}

} // namespace

std::vector<PrintSheet> planSheets(const PrintSetup& setup)
{
    using Layout = PrintSetup::Layout;
    std::vector<PrintSheet> sheets;
    if (setup.layout == Layout::Single) {
        for (const int page : setup.pages)
            sheets.push_back({{page}});
    } else if (setup.layout == Layout::Poster) {
        for (const int page : setup.pages)
            for (int row = 0; row < setup.rows; ++row)
                for (int column = 0; column < setup.columns; ++column)
                    sheets.push_back({{page, {0, 0, 1, 1}, column, row}});
    } else if (setup.layout == Layout::Many) {
        for (size_t i = 0; i < setup.pages.size(); i += size_t(setup.perSheet)) {
            PrintSheet sheet;
            for (size_t k = 0; k < size_t(setup.perSheet) && i + k < setup.pages.size(); ++k)
                sheet.push_back({setup.pages[i + k], {}, int(k), 0}); // 場所は、描くときにページの向きから決める
            sheets.push_back(std::move(sheet));
        }
    } else if (!setup.pages.empty()) {
        std::vector<int> pages = setup.pages;
        while (pages.size() % 4)
            pages.push_back(-1); // 白紙
        const QRectF first(0, 0, 0.5, 1), second(0.5, 0, 0.5, 1);
        const QRectF &left = setup.rightToLeft ? second : first, &right = setup.rightToLeft ? first : second;
        for (size_t s = 0; s < pages.size() / 4; ++s) {
            const size_t last = pages.size() - 1 - 2 * s;
            sheets.push_back({{pages[last], left}, {pages[2 * s], right}});
            sheets.push_back({{pages[2 * s + 1], left}, {pages[last - 1], right}});
        }
    }
    return sheets;
}

bool wantsLandscape(const PrintSetup& setup, const pdf::PageSize& firstPage)
{
    const bool wide = firstPage.width > firstPage.height;
    return wide != turnsPaper(setup);
}

void drawSheet(QPainter& painter, const pdf::Document& document, const PrintSetup& setup, const PrintSheet& sheet, const QRectF& paper, double dpi,
               const std::atomic<bool>& cancelled)
{
    using Layout = PrintSetup::Layout;
    const std::vector<pdf::PageSize> sizes = document.pageSizes();
    const double unit = dpi / 72;
    for (const PrintItem& item : sheet) {
        if (item.page < 0 || cancelled)
            continue;
        const pdf::PageSize& page = sizes[size_t(item.page)];
        QSizeF size(page.width, page.height);
        if (setup.layout == Layout::Poster) {
            // 紙を並べた全体に、のりしろの分だけ重ねて広げる
            const double lap = std::min({setup.overlap / 25.4 * dpi, paper.width() / 2, paper.height() / 2});
            const double stepX = paper.width() - lap, stepY = paper.height() - lap;
            const QSizeF total(stepX * setup.columns + lap, stepY * setup.rows + lap);
            const QSizeF whole = size.scaled(total, Qt::KeepAspectRatio);
            const QPointF at((total.width() - whole.width()) / 2 - stepX * item.column, (total.height() - whole.height()) / 2 - stepY * item.row);
            drawPage(painter, document, item.page, page, 0, QRectF(paper.topLeft() + at, whole), paper, dpi, cancelled);
            painter.setPen(QPen(QColor(150, 150, 150), 0.4 * unit, Qt::DashLine));
            if (lap > 0 && item.column > 0)
                painter.drawLine(QPointF(paper.left() + lap, paper.top()), QPointF(paper.left() + lap, paper.bottom()));
            if (lap > 0 && item.row > 0)
                painter.drawLine(QPointF(paper.left(), paper.top() + lap), QPointF(paper.right(), paper.top() + lap));
            continue;
        }
        QRectF cell = item.cell;
        if (setup.layout == Layout::Many) {
            const pdf::PageSize& first = sizes[size_t(setup.pages[0])];
            const auto [columns, rows] = gridOf(setup.perSheet, first.width > first.height);
            const int column = item.column % columns;
            cell = {double(setup.rightToLeft ? columns - 1 - column : column) / columns, double(item.column / columns) / rows, 1.0 / columns, 1.0 / rows};
        }
        QRectF area(paper.x() + cell.x() * paper.width(), paper.y() + cell.y() * paper.height(), cell.width() * paper.width(), cell.height() * paper.height());
        const double gap = setup.layout == Layout::Many ? 6 * unit : 0;
        area.adjust(gap / 2, gap / 2, -gap / 2, -gap / 2);
        int rotation = 0;
        if (setup.layout == Layout::Single && (size.width() > size.height()) != (area.width() > area.height())) {
            rotation = 90; // 用紙と向きが違うページは、回して入れる
            size.transpose();
        }
        const QSizeF whole = setup.layout == Layout::Single && setup.size == PrintSize::Actual ? size * unit : size.scaled(area.size(), Qt::KeepAspectRatio);
        QRectF target(area.center() - QPointF(whole.width(), whole.height()) / 2, whole);
        drawPage(painter, document, item.page, page, rotation, target, setup.layout == Layout::Single ? paper : area, dpi, cancelled);
        if (setup.layout == Layout::Many && setup.frame) {
            painter.setPen(QPen(QColor(120, 120, 120), 0.5 * unit));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(target);
        }
    }
}

bool printPages(QPrinter& printer, const pdf::Document& document, const PrintSetup& setup, const std::atomic<bool>& cancelled,
                const std::function<void(int)>& progress)
{
    using Layout = PrintSetup::Layout;
    const std::vector<PrintSheet> sheets = planSheets(setup);
    if (sheets.empty())
        return true;
    printer.setFullPage(setup.layout == Layout::Single && setup.size == PrintSize::Actual);
    if (setup.layout != Layout::Single)
        printer.setPageOrientation(wantsLandscape(setup, document.pageSizes()[size_t(setup.pages[0])]) ? QPageLayout::Landscape : QPageLayout::Portrait);
    if (setup.layout == Layout::Booklet)
        printer.setDuplex(QPrinter::DuplexShortSide);
    QPainter painter;
    if (!painter.begin(&printer))
        throw std::runtime_error(Printing::tr("プリンターを使えません").toStdString());
    painter.setRenderHint(QPainter::LosslessImageRendering);
    const int dpi = printer.resolution();
    int done = 0;
    for (const PrintSheet& sheet : sheets) {
        if (cancelled)
            break;
        if (done > 0 && !printer.newPage())
            throw std::runtime_error(Printing::tr("プリンターに次のページを送れません").toStdString());
        drawSheet(painter, document, setup, sheet, {{0, 0}, QSizeF(printer.pageLayout().paintRectPixels(dpi).size())}, dpi, cancelled);
        progress(++done);
    }
    if (cancelled)
        printer.abort();
    painter.end();
    return !cancelled;
}

void printDocument(const ToolContext& tools)
{
    // 保存していない変更も印刷されるよう、今の内容を作業用の場所に書き出す。画面の表示とも取り合わない
    QTemporaryDir folder;
    const QString copy = folder.filePath("print.pdf");
    QString error = tools.tab->writeCopy(copy);
    const std::unique_ptr<pdf::Context> own = tools.context.clone();
    std::unique_ptr<pdf::Document> document;
    if (error.isEmpty())
        try {
            document = std::make_unique<pdf::Document>(*own, toPath(copy), tools.tab->password().toStdString());
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
    if (!error.isEmpty()) {
        QMessageBox::warning(tools.window, Printing::tr("印刷できませんでした"), error);
        return;
    }
    std::optional<Chosen> chosen = askSetup(tools, *document);
    if (!chosen)
        return;
    PrintSetup& setup = chosen->setup;

    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(QFileInfo(tools.tab->path()).fileName());
    if (setup.layout == PrintSetup::Layout::Booklet)
        printer.setDuplex(QPrinter::DuplexShortSide);
    QPrintDialog dialog(&printer, tools.window);
    dialog.setOption(QAbstractPrintDialog::PrintPageRange, false); // ページは、前の画面で決めてある
    if (dialog.exec() != QDialog::Accepted)
        return;
    const bool reversed = printer.pageOrder() == QPrinter::LastPageFirst && setup.layout == PrintSetup::Layout::Single;
    if (reversed)
        std::reverse(setup.pages.begin(), setup.pages.end());

    const int sheets = int(planSheets(setup).size());
    QProgressDialog progress(Printing::tr("印刷しています…"), Printing::tr("中止"), 0, sheets, tools.window);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    std::atomic<bool> cancelled = false;
    QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&] { cancelled = true; });
    QEventLoop loop;
    std::thread thread([&] {
        try {
            removeMarks(*document, chosen->marks);
            printPages(printer, *document, setup, cancelled, [&](int done) {
                QMetaObject::invokeMethod(&progress, [&progress, done] { progress.setValue(done); }, Qt::QueuedConnection);
            });
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });
    loop.exec();
    thread.join();
    progress.close();
    if (!error.isEmpty())
        QMessageBox::warning(tools.window, Printing::tr("印刷できませんでした"), error);
}

} // namespace pagiseal::app
