#include "app/DocumentTools.h"

#include "app/Setup.h"

#include "app/EditLayer.h"
#include "app/DocumentTab.h"
#include "app/PageView.h"
#include "core/pdf/Attachments.h"
#include "core/pdf/Pages.h"
#include "core/pdf/TextSearch.h"
#include "core/stamp/Drawing.h"

#include <QImage>
#include <QClipboard>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QPushButton>
#include <QSettings>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace pagiseal::app {

namespace {
class DocumentTools {
    Q_DECLARE_TR_FUNCTIONS(DocumentTools)
};
} // namespace

void showAttachments(const ToolContext& tools)
{
    const QString title = DocumentTools::tr("添付ファイル");
    ToolDialog dialog(tools.window, title, {});
    dialog.addNote(DocumentTools::tr("PDF の中に、ほかのファイルをそのまま入れておけます。"));
    auto* tree = new QTreeWidget;
    tree->setHeaderLabels({DocumentTools::tr("名前"), DocumentTools::tr("大きさ"), DocumentTools::tr("更新日")});
    tree->setRootIsDecorated(false);
    tree->setMinimumSize(560, 260);
    tree->setColumnWidth(0, 300);
    dialog.body()->addWidget(tree, 1);
    const auto refresh = [&] {
        tree->clear();
        std::vector<pdf::Attachment> all;
        tools.tab->perform([&](pdf::Document& d) { all = pdf::listAttachments(d); });
        for (const pdf::Attachment& a : all) {
            auto* item = new QTreeWidgetItem(tree, {QString::fromStdString(a.name), a.size >= 0 ? QLocale().formattedDataSize(a.size) : QString(),
                                                    a.modified > 0 ? QDateTime::fromSecsSinceEpoch(a.modified).toString("yyyy/MM/dd HH:mm") : QString()});
            item->setData(0, Qt::UserRole, a.index);
        }
        if (tree->topLevelItemCount() > 0)
            tree->setCurrentItem(tree->topLevelItem(0));
    };
    auto* add = dialog.buttons()->addButton(DocumentTools::tr("追加…"), QDialogButtonBox::ActionRole);
    auto* extract = dialog.buttons()->addButton(DocumentTools::tr("取り出す…"), QDialogButtonBox::ActionRole);
    auto* remove = dialog.buttons()->addButton(DocumentTools::tr("削除"), QDialogButtonBox::ActionRole);
    const auto sync = [&] {
        extract->setEnabled(tree->currentItem());
        remove->setEnabled(tree->currentItem());
    };
    QObject::connect(tree, &QTreeWidget::currentItemChanged, &dialog, sync);
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        for (const QString& file : QFileDialog::getOpenFileNames(&dialog, title)) {
            try {
                tools.tab->worker()->edit([name = QFileInfo(file).fileName().toStdString(), type = QMimeDatabase().mimeTypeForFile(file).name().toStdString(), data = toBytes(readFile(file))](pdf::Document& d) {
                    pdf::addAttachment(d, name, type, data);
                });
            } catch (const std::exception& e) {
                QMessageBox::warning(&dialog, title, QString::fromUtf8(e.what()));
            }
        }
        refresh();
    });
    QObject::connect(extract, &QPushButton::clicked, &dialog, [&] {
        const QTreeWidgetItem* item = tree->currentItem();
        // 中に書かれた名前は信用せず、フォルダの指定などを取り除く
        const QString safe = QFileInfo(item->text(0).replace(u'\\', u'/')).fileName();
        const QString path = QFileDialog::getSaveFileName(&dialog, title, QFileInfo(tools.tab->path()).absolutePath() + '/' + safe);
        if (path.isEmpty())
            return;
        std::vector<unsigned char> data;
        QString error = tools.tab->perform([&, index = item->data(0, Qt::UserRole).toInt()](pdf::Document& d) { data = pdf::attachmentData(d, index); });
        try {
            if (error.isEmpty())
                writeFile(path, toByteArray(data));
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        if (!error.isEmpty())
            QMessageBox::warning(&dialog, title, error);
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        tools.tab->worker()->edit([index = tree->currentItem()->data(0, Qt::UserRole).toInt()](pdf::Document& d) { pdf::removeAttachment(d, index); });
        refresh();
    });
    refresh();
    sync();
    dialog.exec();
}

void resizeSheets(const ToolContext& tools)
{
    const QString title = DocumentTools::tr("用紙の大きさを変える");
    ToolDialog dialog(tools.window, title, DocumentTools::tr("変える"));
    const int count = tools.tab->view()->pageCount();
    dialog.addPages(QStringLiteral("1-%1").arg(count), count);
    auto* size = new QComboBox;
    const struct {
        const char* name;
        double width, height;
    } papers[] = {{"A4", 210, 297}, {"A3", 297, 420}, {"A5", 148, 210}, {"B4", 257, 364}, {"B5", 182, 257}, {"Letter", 215.9, 279.4}};
    for (const auto& p : papers)
        size->addItem(QString::fromLatin1(p.name));
    size->addItem(DocumentTools::tr("自由に決める"));
    dialog.rows()->addRow(DocumentTools::tr("用紙"), size);
    auto *width = new QDoubleSpinBox, *height = new QDoubleSpinBox;
    for (auto* box : {width, height}) {
        box->setRange(20, 5000);
        box->setSuffix(" mm");
        box->setDecimals(1);
    }
    dialog.rows()->addRow(DocumentTools::tr("幅"), width);
    dialog.rows()->addRow(DocumentTools::tr("高さ"), height);
    auto* turn = new QCheckBox(DocumentTools::tr("横長のページは、横向きの用紙にする"));
    turn->setChecked(true);
    dialog.rows()->addRow(QString(), turn);
    auto* fit = new QCheckBox(DocumentTools::tr("内容も用紙に合わせて拡大・縮小する"));
    fit->setChecked(true);
    dialog.rows()->addRow(QString(), fit);
    const auto sync = [&, rows = std::to_array(papers)](int i) {
        const bool custom = i >= int(rows.size());
        width->setEnabled(custom);
        height->setEnabled(custom);
        if (!custom) {
            width->setValue(rows[size_t(i)].width);
            height->setValue(rows[size_t(i)].height);
        }
    };
    QObject::connect(size, &QComboBox::currentIndexChanged, &dialog, sync);
    sync(0);
    if (!dialog.run())
        return;
    const float w = float(width->value() * stamp::kPointsPerMm), h = float(height->value() * stamp::kPointsPerMm);
    std::vector<int> straight, turned;
    for (const int page : dialog.pages()) {
        const pdf::PageSize s = tools.tab->info()->sizes[size_t(page)];
        (turn->isChecked() && (s.width > s.height) != (w > h) ? turned : straight).push_back(page);
    }
    tools.tab->worker()->edit([straight, turned, w, h, scale = fit->isChecked()](pdf::Document& d) {
        d.operation("用紙の大きさ", [&] {
            if (!straight.empty())
                pdf::resizePages(d, straight, {w, h}, scale);
            if (!turned.empty())
                pdf::resizePages(d, turned, {h, w}, scale);
        });
    });
}

void searchFolder(const ToolContext& tools)
{
    const QString title = DocumentTools::tr("フォルダの中の PDF を検索");
    ToolDialog dialog(tools.window, title, {});
    QSettings settings;
    auto* text = new QLineEdit;
    dialog.rows()->addRow(DocumentTools::tr("探す文字"), text);
    auto* folder = new QPushButton(QDir::toNativeSeparators(settings.value("search/folder", settings.value("window/folder", QDir::homePath())).toString()));
    folder->setAutoDefault(false);
    dialog.rows()->addRow(DocumentTools::tr("フォルダ"), folder);
    QObject::connect(folder, &QPushButton::clicked, &dialog, [&] {
        if (const QString f = QFileDialog::getExistingDirectory(&dialog, title, QDir::fromNativeSeparators(folder->text())); !f.isEmpty())
            folder->setText(QDir::toNativeSeparators(f));
    });
    auto* deep = new QCheckBox(DocumentTools::tr("中のフォルダも探す"));
    deep->setChecked(true);
    dialog.rows()->addRow(QString(), deep);
    auto* start = new QPushButton(DocumentTools::tr("探す"));
    start->setDefault(true);
    dialog.rows()->addRow(QString(), start);
    auto* tree = new QTreeWidget;
    tree->setHeaderHidden(true);
    tree->setMinimumSize(640, 320);
    dialog.body()->addWidget(tree, 1);
    auto* status = new QLabel;
    status->setWordWrap(true);
    dialog.body()->addWidget(status);
    struct Found {
        QString file;
        std::vector<std::pair<int, QString>> places;
    };
    const auto run = [&] {
        const pdf::FoldedText needle = pdf::foldForSearch(text->text().toStdU32String());
        if (needle.text.empty())
            return;
        const QString root = QDir::fromNativeSeparators(folder->text());
        settings.setValue("search/folder", root);
        QStringList files;
        QDirIterator it(root, {"*.pdf", "*.PDF"}, QDir::Files | QDir::Readable, deep->isChecked() ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
        while (it.hasNext() && files.size() < 5000)
            files << it.next();
        files.sort();
        std::vector<Found> found;
        QStringList skipped;
        int images = 0;
        runInBackground(&dialog, tools.context, title, DocumentTools::tr("%1 個の PDF を調べています…").arg(files.size()), int(files.size()), [&](pdf::Context& context, TaskProgress& progress) {
            for (qsizetype i = 0; i < files.size(); ++i) {
                if (!progress.step(int(i)))
                    return;
                try {
                    pdf::Document d(context, toPath(files[i]));
                    Found f{files[i], {}};
                    bool any = false;
                    for (int p = 0; p < d.pageCount() && !progress.cancelled() && f.places.size() < 200; ++p) {
                        const auto chars = d.textChars(p);
                        any = any || !chars.empty();
                        for (const pdf::TextMatch& m : pdf::findText(pdf::foldForSearch(chars), needle)) {
                            std::u32string around;
                            for (int k = std::max(0, m.first - 15); k <= std::min(int(chars.size()) - 1, m.last + 25); ++k)
                                around += chars[size_t(k)].code;
                            f.places.emplace_back(p, QString::fromStdU32String(around).simplified());
                        }
                    }
                    images += !any;
                    if (!f.places.empty())
                        found.push_back(std::move(f));
                } catch (const std::exception&) {
                    skipped << QFileInfo(files[i]).fileName();
                }
            }
        });
        tree->clear();
        for (const Found& f : found) {
            auto* item = new QTreeWidgetItem(tree, {DocumentTools::tr("%1（%2 か所）").arg(QDir(root).relativeFilePath(f.file)).arg(f.places.size())});
            item->setData(0, Qt::UserRole, f.file);
            item->setToolTip(0, QDir::toNativeSeparators(f.file));
            for (const auto& [page, around] : f.places) {
                auto* place = new QTreeWidgetItem(item, {DocumentTools::tr("%1 ページ：%2").arg(page + 1).arg(around)});
                place->setData(0, Qt::UserRole, f.file);
                place->setData(0, Qt::UserRole + 1, page);
            }
            item->setExpanded(found.size() < 20);
        }
        QString summary = DocumentTools::tr("%1 個のうち %2 個の PDF で見つかりました。ダブルクリックで開きます。").arg(files.size()).arg(found.size());
        if (images)
            summary += DocumentTools::tr("\n文字のない PDF（スキャンなど）が %1 個あり、その中は探せません。").arg(images);
        if (!skipped.isEmpty())
            summary += DocumentTools::tr("\n開けなかった PDF：%1").arg(skipped.mid(0, 10).join(QStringLiteral("、")) + (skipped.size() > 10 ? QStringLiteral("…") : QString()));
        status->setText(summary);
    };
    QObject::connect(start, &QPushButton::clicked, &dialog, run);
    QString open;
    int page = 0;
    QObject::connect(tree, &QTreeWidget::itemActivated, &dialog, [&](QTreeWidgetItem* item) {
        if (!item->parent() && item->childCount() > 0)
            item = item->child(0);
        open = item->data(0, Qt::UserRole).toString();
        page = item->data(0, Qt::UserRole + 1).toInt();
        dialog.reject();
    });
    dialog.exec();
    if (!open.isEmpty()) {
        QVariantMap pages = settings.value("recent/pages").toMap(); // 開いたときに、このページを見せる
        pages[open] = page;
        settings.setValue("recent/pages", pages);
        tools.open(open);
    }
}

void copyArea(const ToolContext& tools)
{
    tools.tab->view()->editing()->askArea([tools](int page, const QRectF& asked) {
        const QSizeF sheet = tools.tab->view()->pageSize(page);
        QRectF area = asked.intersected(QRectF({0, 0}, sheet));
        if (area.width() < 2 || area.height() < 2)
            area = QRectF({0, 0}, sheet); // クリックだけなら、ページ全体
        const double scale = std::min(300 / 72.0, 8000 / std::max(area.width(), area.height()));
        const QRect pixels = QRectF(area.topLeft() * scale, area.size() * scale).toAlignedRect();
        QImage image(pixels.size(), QImage::Format_RGB888);
        const QString error = tools.tab->perform([&](pdf::Document& d) {
            d.renderArea(page, {float(scale), 0, pixels.x(), pixels.y(), pixels.width(), pixels.height()}, image.bits(), int(image.bytesPerLine()));
        });
        if (!error.isEmpty())
            QMessageBox::warning(tools.window, DocumentTools::tr("範囲のコピー"), error);
        else if (!copyToClipboard(image))
            QMessageBox::warning(tools.window, DocumentTools::tr("範囲のコピー"), DocumentTools::tr("ほかのアプリがクリップボードを使っているため、コピーできませんでした。もう一度お試しください"));
    });
}

} // namespace pagiseal::app
