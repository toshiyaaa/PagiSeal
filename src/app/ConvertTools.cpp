#include "app/ConvertTools.h"

#include "app/DocumentTab.h"
#include "app/PageView.h"
#include "app/Theme.h"
#include "core/pdf/Attachments.h"
#include "core/pdf/Pages.h"
#include "platform/OfficeConverter.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QUrl>

namespace pagiseal::app {

namespace {

class ConvertTools {
    Q_DECLARE_TR_FUNCTIONS(ConvertTools)
};

void append(QByteArray& out, quint32 value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out += char(value >> (8 * i) & 0xFF);
}

// 1 ページ分を TIFF の形で足す。中身は可逆圧縮（Deflate）。戻り値は、次のページの場所を書く位置
qsizetype appendTiff(QByteArray& out, const pdf::Image& image, int dpi, qsizetype link)
{
    if (out.isEmpty()) {
        out += QByteArray("II*\0", 4);
        append(out, 0, 4);
        link = 4;
    }
    const auto patch = [&out](qsizetype at, quint32 value) {
        for (int i = 0; i < 4; ++i)
            out[at + i] = char(value >> (8 * i) & 0xFF);
    };
    const auto pad = [&out] {
        if (out.size() % 2)
            out += '\0';
    };
    const quint32 strip = quint32(out.size());
    // qCompress は、先頭の 4 バイトの後ろが zlib の形になっている
    const QByteArray data = qCompress(image.rgb.data(), qsizetype(image.rgb.size()), 6).mid(4);
    out += data;
    pad();
    const quint32 bits = quint32(out.size());
    for (int i = 0; i < 3; ++i)
        append(out, 8, 2);
    const quint32 resolution = quint32(out.size());
    append(out, quint32(dpi), 4);
    append(out, 1, 4);
    patch(link, quint32(out.size()));
    const struct {
        quint16 tag, type;
        quint32 count, value;
    } entries[] = {{256, 4, 1, quint32(image.width)}, {257, 4, 1, quint32(image.height)}, {258, 3, 3, bits}, {259, 3, 1, 8}, {262, 3, 1, 2},
                   {273, 4, 1, strip}, {277, 3, 1, 3}, {278, 4, 1, quint32(image.height)}, {279, 4, 1, quint32(data.size())},
                   {282, 5, 1, resolution}, {283, 5, 1, resolution}, {284, 3, 1, 1}, {296, 3, 1, 2}};
    append(out, quint32(std::size(entries)), 2);
    for (const auto& e : entries) {
        append(out, e.tag, 2);
        append(out, e.type, 2);
        append(out, e.count, 4);
        append(out, e.value, 4);
    }
    link = out.size();
    append(out, 0, 4);
    return link;
}

// 足りないソフトがあれば知らせる
bool lacksOffice(const ToolContext& tools, const QString& title, const QStringList& missing)
{
    if (!missing.isEmpty())
        showInfo(tools.window, title, ConvertTools::tr("この機能を使うには、このパソコンに %1 が入っている必要があります。"
                                                       "\n\nほかのパソコンの Word や Excel で［名前を付けて保存］を押し、種類を［PDF］にして保存したファイルも、そのまま開けます。")
                                          .arg(missing.join(ConvertTools::tr("と"))));
    return !missing.isEmpty();
}

} // namespace

QString officeFilter()
{
    return ConvertTools::tr("文書") + " (*.docx *.docm *.doc *.rtf *.odt *.txt *.xlsx *.xlsm *.xlsb *.xls *.csv *.ods *.pptx *.pptm *.ppsx *.ppt *.pps *.odp)";
}

QStringList writeImages(const pdf::Document& document, const std::vector<int>& pages, ImageFormat format, int dpi, const QString& output,
                        const std::function<bool(int)>& progress)
{
    QStringList files;
    QByteArray tiff;
    qsizetype link = 0;
    const QFileInfo info(output);
    const int digits = int(QString::number(document.pageCount()).size());
    for (size_t i = 0; i < pages.size(); ++i) {
        if (progress && !progress(int(i)))
            return files;
        const pdf::Image image = document.render(pages[i], float(dpi));
        if (format == ImageFormat::Tiff) {
            link = appendTiff(tiff, image, dpi, link);
            if (tiff.size() > 1'900'000'000)
                throw std::runtime_error(ConvertTools::tr("画像が大きすぎます。細かさを下げるか、ページを減らしてください").toStdString());
            continue;
        }
        QImage picture(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888);
        picture.setDotsPerMeterX(int(std::lround(dpi / 0.0254)));
        picture.setDotsPerMeterY(int(std::lround(dpi / 0.0254)));
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        if (!picture.save(&buffer, format == ImageFormat::Png ? "PNG" : "JPEG", format == ImageFormat::Png ? -1 : 90))
            throw std::runtime_error(ConvertTools::tr("画像を作れませんでした").toStdString());
        const QString path = pages.size() == 1 ? output
                                               : QStringLiteral("%1/%2_%3.%4").arg(info.absolutePath(), info.completeBaseName()).arg(pages[i] + 1, digits, 10, QChar(u'0')).arg(info.suffix());
        writeFile(path, data);
        files << path;
    }
    if (format == ImageFormat::Tiff) {
        writeFile(output, tiff);
        files << output;
    }
    return files;
}

void convertPdf(const ToolContext& tools)
{
    const QString title = ConvertTools::tr("ほかの形式に変換");
    ToolDialog dialog(tools.window, title, ConvertTools::tr("変換"));
    struct Kind {
        QString name, extension, note;
        int convert; // pdf::ConvertFormat。画像なら -1
        ImageFormat image = ImageFormat::Png;
    };
    const QString limits = ConvertTools::tr("元の PDF には段落や表の情報がないことが多いため、見た目から推定します。完全には再現できません。\nスキャンした PDF は、先に［文字認識］をしてください。");
    const Kind kinds[] = {{ConvertTools::tr("Word 文書"), ".docx", limits, int(pdf::ConvertFormat::Word)},
                          {ConvertTools::tr("Excel ブック"), ".xlsx", ConvertTools::tr("ページごとに 1 枚のシートにします。\n") + limits, int(pdf::ConvertFormat::Excel)},
                          {ConvertTools::tr("PowerPoint"), ".pptx", ConvertTools::tr("ページごとに 1 枚のスライドにします。\n") + limits, int(pdf::ConvertFormat::PowerPoint)},
                          {ConvertTools::tr("表だけを CSV に"), ".csv", ConvertTools::tr("見つかった表だけを書き出します。\n") + limits, int(pdf::ConvertFormat::Csv)},
                          {ConvertTools::tr("文字だけをテキストに"), ".txt", ConvertTools::tr("文字だけを、読む順に書き出します。"), int(pdf::ConvertFormat::Text)},
                          {ConvertTools::tr("画像（PNG）"), ".png", ConvertTools::tr("ページごとに 1 つのファイルにします。"), -1, ImageFormat::Png},
                          {ConvertTools::tr("画像（JPEG）"), ".jpg", ConvertTools::tr("ページごとに 1 つのファイルにします。写真の多い PDF に向いています。"), -1, ImageFormat::Jpeg},
                          {ConvertTools::tr("画像（TIFF、複数ページ）"), ".tiff", ConvertTools::tr("すべてのページを 1 つのファイルにします。"), -1, ImageFormat::Tiff}};
    auto* format = new QComboBox;
    for (const Kind& k : kinds)
        format->addItem(k.name);
    dialog.rows()->addRow(ConvertTools::tr("形式"), format);
    const int count = tools.tab->view()->pageCount();
    dialog.addPages(QStringLiteral("1-%1").arg(count), count);
    auto* dpi = new QSpinBox;
    dpi->setRange(50, 600);
    dpi->setSingleStep(50);
    dpi->setValue(200);
    dpi->setSuffix(" dpi");
    dialog.rows()->addRow(ConvertTools::tr("画像の細かさ"), dpi);
    QLabel* note = dialog.addNote({});
    note->setMinimumHeight(note->fontMetrics().lineSpacing() * 4);
    note->setAlignment(Qt::AlignTop);
    const auto sync = [&](int i) {
        theme::setNote(note, kinds[i].note);
        dpi->setEnabled(kinds[i].convert < 0);
    };
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, sync);
    sync(0);
    if (!dialog.run())
        return;
    const Kind& kind = kinds[format->currentIndex()];
    const std::vector<int> pages = dialog.pages();
    const bool separate = kind.convert < 0 && kind.image != ImageFormat::Tiff && pages.size() > 1;
    QString output;
    if (separate) { // ページごとのファイルは、フォルダの中に新しい名前で作る
        const QFileInfo original(tools.tab->path());
        const QString folder = QFileDialog::getExistingDirectory(tools.window, ConvertTools::tr("保存するフォルダ"), original.absolutePath());
        if (folder.isEmpty())
            return;
        for (int n = 1; output.isEmpty() || !QDir(folder).entryList({QFileInfo(output).completeBaseName() + "_*" + kind.extension}).isEmpty(); ++n)
            output = folder + '/' + original.completeBaseName() + (n > 1 ? QStringLiteral("(%1)").arg(n) : QString()) + kind.extension;
    } else {
        output = askOutput(tools, title, {}, kind.name + " (*" + kind.extension + ')', kind.extension);
    }
    if (output.isEmpty())
        return;
    QStringList files{output};
    const bool ok = runWithCopy(tools, title, ConvertTools::tr("変換しています…"), int(pages.size()), [&, size = dpi->value()](pdf::Document& d, TaskProgress& progress) {
        const auto step = [&](int done) { return progress.step(done); };
        if (kind.convert >= 0)
            pdf::convertDocument(d, pages, pdf::ConvertFormat(kind.convert), toPath(output), step);
        else
            files = writeImages(d, pages, kind.image, size, output, step);
    });
    if (!ok || files.isEmpty())
        return;
    QMessageBox box(QMessageBox::Information, title, files.size() > 1 ? ConvertTools::tr("%1 個のファイルを作りました。").arg(files.size()) : ConvertTools::tr("「%1」を作りました。").arg(QFileInfo(files[0]).fileName()),
                    QMessageBox::NoButton, tools.window);
    const QPushButton* open = box.addButton(files.size() > 1 ? ConvertTools::tr("フォルダを開く") : ConvertTools::tr("開く"), QMessageBox::AcceptRole);
    box.addButton(ConvertTools::tr("閉じる"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() == open)
        QDesktopServices::openUrl(QUrl::fromLocalFile(files.size() > 1 ? QFileInfo(files[0]).absolutePath() : files[0]));
}

// ---- Microsoft Office

void officeToPdf(const ToolContext& tools, QStringList files)
{
    const QString title = ConvertTools::tr("Word・Excel などを PDF にする");
#ifndef Q_OS_WIN
    showInfo(tools.window, title, ConvertTools::tr("この機能は、Windows 版でだけ使えます。"
                                                   "\n\nお使いの文書ソフトで PDF として書き出したファイルは、そのまま開けます。"));
    return;
#endif
    if (!isInstalled(OfficeApp::Word) && !isInstalled(OfficeApp::Excel) && !isInstalled(OfficeApp::PowerPoint)) {
        lacksOffice(tools, title, {QStringLiteral("Microsoft Office（Word・Excel・PowerPoint）")});
        return;
    }
    if (files.isEmpty())
        files = QFileDialog::getOpenFileNames(tools.window, title, {}, officeFilter());
    if (files.isEmpty() || lacksOffice(tools, title, missingOffice(files)))
        return;
    QString folder = QFileInfo(files[0]).absolutePath();
    QStringList outputs;
    if (files.size() == 1) {
        QString path = QFileDialog::getSaveFileName(tools.window, title, folder + '/' + QFileInfo(files[0]).completeBaseName() + ".pdf", ConvertTools::tr("PDF ファイル (*.pdf)"));
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += ".pdf";
        outputs << path;
    } else {
        folder = QFileDialog::getExistingDirectory(tools.window, ConvertTools::tr("保存するフォルダ"), folder);
        if (folder.isEmpty())
            return;
        for (const QString& f : files) { // 同じ名前で違う形式のファイルが重ならないようにする
            QString path;
            for (int n = 1; path.isEmpty() || outputs.contains(path) || QFile::exists(path); ++n)
                path = folder + '/' + QFileInfo(f).completeBaseName() + (n > 1 ? QStringLiteral("_%1").arg(n) : QString()) + ".pdf";
            outputs << path;
        }
    }
    QStringList problems; // 1 つできなくても、残りは続ける
    const bool ok = runInBackground(tools.window, tools.context, title, ConvertTools::tr("変換しています…"), int(files.size()), [&](pdf::Context&, TaskProgress& progress) {
        OfficeBatch office([&] { return progress.cancelled(); });
        for (qsizetype i = 0; i < files.size(); ++i)
            try {
                if (!progress.step(int(i)) || !office.convert(files[i], outputs[i]))
                    return;
            } catch (const std::exception& e) {
                problems << QString::fromUtf8(e.what());
            }
    });
    if (!ok)
        return;
    if (!problems.isEmpty()) {
        const qsizetype made = files.size() - problems.size();
        QMessageBox::warning(tools.window, title, (made > 0 ? ConvertTools::tr("%1 個の PDF を作りました。できなかったものがあります。\n\n").arg(made) : QString()) + problems.join("\n\n"));
        return;
    }
    if (outputs.size() == 1)
        tools.open(outputs[0]);
    else
        showInfo(tools.window, title, ConvertTools::tr("%1 個の PDF を作りました。\n%2").arg(outputs.size()).arg(QDir::toNativeSeparators(folder)));
}

void rewriteInOffice(const ToolContext& tools)
{
    const QString title = ConvertTools::tr("Word に変換して大きく書き直す");
#ifndef Q_OS_WIN
    showInfo(tools.window, title, ConvertTools::tr("この機能は、Windows 版でだけ使えます。"
                                                   "\n\nPDF を Word 文書にするときは、［ファイル］→［ほかの形式に変換…］を使ってください。"));
    return;
#endif
    if (lacksOffice(tools, title, missingOffice({"document.docx"})))
        return;
    ToolDialog dialog(tools.window, title, ConvertTools::tr("変換して開く"));
    dialog.addNote(ConvertTools::tr("文章を何段落も書き直すときは、Word の文書に変換して編集し、PDF に戻すほうが確実です。\n\n"
                                    "1. この PDF を Word 文書に変換し、Word で開きます（元の PDF は変わりません）\n"
                                    "2. 書き直して、保存して閉じます\n"
                                    "3. ［ファイル］→［Word・Excel などを PDF にする］で、PDF に戻します\n\n"
                                    "見た目は、元の PDF と少し変わることがあります。"));
    if (!dialog.run())
        return;
    const QString output = askOutput(tools, title, ConvertTools::tr("_書き直し"), ConvertTools::tr("Word 文書") + " (*.docx)", ".docx");
    if (output.isEmpty())
        return;
    std::vector<int> pages;
    for (int p = 0; p < tools.tab->view()->pageCount(); ++p)
        pages.push_back(p);
    if (runWithCopy(tools, title, ConvertTools::tr("変換しています…"), int(pages.size()), [&](pdf::Document& d, TaskProgress& progress) {
            pdf::convertDocument(d, pages, pdf::ConvertFormat::Word, toPath(output), [&](int done) { return progress.step(done); });
        }))
        QDesktopServices::openUrl(QUrl::fromLocalFile(output));
}

void clipboardToPdf(const ToolContext& tools)
{
    const QString title = ConvertTools::tr("コピーした画像から PDF を作る");
    const QImage image = QApplication::clipboard()->image();
    if (image.isNull()) {
        showInfo(tools.window, title, ConvertTools::tr("クリップボードに画像がありません。先に、画像をコピーしてください"));
        return;
    }
    QString path = QFileDialog::getSaveFileName(tools.window, title, QDir::homePath() + '/' + ConvertTools::tr("画像") + ".pdf", ConvertTools::tr("PDF ファイル (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    try {
        const std::unique_ptr<pdf::Context> context = tools.context.clone();
        pdf::Document d(*context);
        pdf::insertImagePage(d, 0, toBytes(png), {});
        d.saveAs(toPath(path));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
        return;
    }
    tools.open(path);
}

void blankPdf(const ToolContext& tools)
{
    const QString title = ConvertTools::tr("白紙の PDF を作る");
    ToolDialog dialog(tools.window, title, ConvertTools::tr("次へ"));
    const struct {
        QString name;
        double width, height; // mm
    } papers[] = {{"A4", 210, 297}, {"A3", 297, 420}, {"A5", 148, 210}, {"B4", 257, 364}, {"B5", 182, 257}, {ConvertTools::tr("はがき"), 100, 148}};
    auto* paper = new QComboBox;
    for (const auto& p : papers)
        paper->addItem(p.name);
    dialog.rows()->addRow(ConvertTools::tr("用紙"), paper);
    auto* turn = new QComboBox;
    turn->addItems({ConvertTools::tr("縦向き"), ConvertTools::tr("横向き")});
    dialog.rows()->addRow(ConvertTools::tr("紙の向き"), turn);
    auto* lines = new QComboBox; // pdf::Ruling の順
    lines->addItems({ConvertTools::tr("なし（白紙）"), ConvertTools::tr("横の線（横書き用）"), ConvertTools::tr("縦の線（縦書き用）"), ConvertTools::tr("方眼（5 mm）")});
    dialog.rows()->addRow(ConvertTools::tr("紙の線"), lines);
    auto* count = new QSpinBox;
    count->setRange(1, 200);
    count->setSuffix(ConvertTools::tr(" 枚"));
    dialog.rows()->addRow(ConvertTools::tr("枚数"), count);
    dialog.addNote(ConvertTools::tr("できた PDF には、［書き込み］の［文字を書く］で文字を、［画像を貼る］で写真を入れられます。"));
    if (!dialog.run())
        return;
    QString path = QFileDialog::getSaveFileName(tools.window, title, QDir::homePath() + '/' + ConvertTools::tr("新しい書類") + ".pdf", ConvertTools::tr("PDF ファイル (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    constexpr double k = 72 / 25.4;
    const auto& p = papers[paper->currentIndex()];
    pdf::PageSize size{float(p.width * k), float(p.height * k)};
    if (turn->currentIndex() == 1)
        std::swap(size.width, size.height);
    try {
        const std::unique_ptr<pdf::Context> context = tools.context.clone();
        pdf::Document d(*context);
        for (int i = 0; i < count->value(); ++i)
            pdf::insertBlankPage(d, i, size, pdf::Ruling(lines->currentIndex()));
        d.saveAs(toPath(path));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
        return;
    }
    tools.open(path);
}

void saveArchive(const ToolContext& tools)
{
    const QString title = ConvertTools::tr("長期保存用（PDF/A）で保存");
    ToolDialog dialog(tools.window, title, ConvertTools::tr("次へ"));
    dialog.addNote(ConvertTools::tr("何年たっても同じように表示できる形式（PDF/A-2b）の PDF を、別のファイルに作ります。"
                                    "\n動くプログラムや、開くためのパスワードは入れられないため、取り除きます。"
                                    "\n\n検査は簡易的なものです。提出先が決まった検査ソフトを指定しているときは、そのソフトでも確かめてください。"));
    if (!dialog.run())
        return;
    const QString output = askOutput(tools, title, "_PDFA", ConvertTools::tr("PDF ファイル (*.pdf)"), ".pdf");
    if (output.isEmpty())
        return;
    std::vector<std::string> problems;
    if (const QString error = tools.tab->perform([&](pdf::Document& d) { problems = pdf::writeArchive(d, toPath(output)); }); !error.isEmpty()) {
        QMessageBox::warning(tools.window, title, error);
        return;
    }
    if (problems.empty()) {
        showInfo(tools.window, title, ConvertTools::tr("保存しました。簡易検査では、問題は見つかりませんでした。"));
        return;
    }
    QStringList list;
    for (const std::string& p : problems)
        list << QStringLiteral("・") + QString::fromStdString(p);
    QMessageBox::warning(tools.window, title, ConvertTools::tr("保存しましたが、次の点が PDF/A の決まりに合っていません。\n\n%1").arg(list.join(u'\n')));
}

} // namespace pagiseal::app
