#include "app/PageActions.h"

#include "app/ImageFile.h"
#include "app/BackgroundTask.h"
#include "app/CombineDialog.h"
#include "app/DocumentTab.h"
#include "app/PageRange.h"
#include "app/PageView.h"
#include "app/Theme.h"
#include "app/ThumbnailPanel.h"

#include <QAction>
#include <QBuffer>
#include <QDir>
#include <QFileDialog>
#include <QImageReader>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>

#include <algorithm>

namespace pagiseal::app {

PageActions::PageActions(const pdf::Context& context, std::function<DocumentTab*()> current, QWidget* window)
    : QObject(window), m_context(context), m_current(std::move(current)), m_window(window)
{
    add(tr("右に 90° 回す"), tr("右に回す"), "rotate-right", &PageActions::rotateRight);
    add(tr("左に 90° 回す"), tr("左に回す"), "rotate-left", &PageActions::rotateLeft);
    add(tr("削除"), tr("削除"), "delete", &PageActions::remove);
    add(tr("複製"), tr("複製"), "duplicate", &PageActions::duplicate);
    separator();
    add(tr("白紙を入れる"), tr("白紙を足す"), "page-blank", &PageActions::insertBlank);
    add(tr("PDF や画像を入れる…"), tr("PDF・画像を足す"), "page-files", &PageActions::insertFiles);
    add(tr("ほかの PDF のページと差し替える…"), tr("差し替える"), "replace", &PageActions::replace);
    separator();
    add(tr("別の PDF に取り出す…"), tr("取り出す"), "extract", &PageActions::extract);
    add(tr("分割…"), tr("分ける"), "split", &PageActions::split);
    separator();
    add(tr("余白を切り取る…"), tr("余白を切る"), "crop", &PageActions::crop);
    add(tr("切り取りを元に戻す"), tr("余白を戻す"), "uncrop", &PageActions::uncrop);
    separator();
    add(tr("ページ番号・日付を入れる…"), tr("番号を入れる"), "numbers", &PageActions::numbers);
    add(tr("透かしを入れる…"), tr("透かし"), "watermark", &PageActions::watermark);
    add(tr("背景を付ける…"), tr("背景"), "background", &PageActions::background);
}

QAction* PageActions::add(const QString& text, const QString& shortText, const QString& icon, void (PageActions::*run)(DocumentTab*))
{
    auto* action = new QAction(text, this);
    action->setIconText(shortText);
    action->setObjectName("page-" + icon);
    m_icons.emplace_back(action, icon);
    connect(action, &QAction::triggered, this, [this, run] {
        if (DocumentTab* tab = m_current(); tab && tab->isOpen()) {
            tab->view()->finishInput();
            (this->*run)(tab);
        }
    });
    m_actions.push_back(action);
    return action;
}

void PageActions::refreshIcons()
{
    for (const auto& [action, name] : m_icons)
        action->setIcon(theme::icon(name));
}

void PageActions::fill(QMenu* menu) const
{
    for (QAction* a : m_actions) {
        if (a)
            menu->addAction(a);
        else
            menu->addSeparator();
    }
}

void PageActions::attach(DocumentTab* tab, QObject* link)
{
    ThumbnailPanel* list = tab->thumbnails();
    connect(list, &ThumbnailPanel::pagesMoved, link, [this, tab](const std::vector<int>& pages, int before) { move(tab, pages, before); });
    connect(list, &ThumbnailPanel::filesDropped, link, [this, tab](const QStringList& files, int before) { insert(tab, files, before, {}); });
    connect(list, &ThumbnailPanel::deleteRequested, link, [this, tab] { remove(tab); });
    connect(list, &ThumbnailPanel::menuRequested, link, [this](const QPoint& position) {
        QMenu menu(m_window);
        fill(&menu);
        menu.exec(position);
    });
}

// 一覧で選んでいるページ。選んでいなければ、今見ているページ
std::vector<int> PageActions::targets(DocumentTab* tab) const
{
    std::vector<int> pages = tab->thumbnails()->selectedPages();
    if (pages.empty())
        pages.push_back(tab->view()->currentPage());
    return pages;
}

PageSample PageActions::sample(DocumentTab* tab) const
{
    const int page = tab->view()->currentPage(), count = tab->view()->pageCount();
    const std::vector<int> chosen = targets(tab);
    QString range = QStringLiteral("1-%1").arg(count);
    if (count == 1)
        range = "1";
    if (chosen.size() > 1) { // 一覧で複数を選んでいるときは、それを対象にする
        QStringList parts;
        for (size_t i = 0; i < chosen.size();) {
            size_t end = i;
            while (end + 1 < chosen.size() && chosen[end + 1] == chosen[end] + 1)
                ++end;
            parts << (end == i ? QString::number(chosen[i] + 1) : QStringLiteral("%1-%2").arg(chosen[i] + 1).arg(chosen[end] + 1));
            i = end + 1;
        }
        range = parts.join(", ");
    }
    return {tab->view()->preview(page), tab->info()->sizes[size_t(page)], page, count, QFileInfo(tab->path()).completeBaseName(), range};
}

void PageActions::rotateRight(DocumentTab* tab)
{
    tab->worker()->edit([pages = targets(tab)](pdf::Document& d) { pdf::rotatePages(d, pages, 90); });
}

void PageActions::rotateLeft(DocumentTab* tab)
{
    tab->worker()->edit([pages = targets(tab)](pdf::Document& d) { pdf::rotatePages(d, pages, -90); });
}

void PageActions::remove(DocumentTab* tab)
{
    const std::vector<int> pages = targets(tab);
    if (int(pages.size()) >= tab->view()->pageCount()) {
        QMessageBox::information(m_window, tr("ページの削除"), tr("すべてのページを削除することはできません"));
        return;
    }
    tab->worker()->edit([pages](pdf::Document& d) { pdf::deletePages(d, pages); });
}

void PageActions::duplicate(DocumentTab* tab)
{
    const std::vector<int> pages = targets(tab);
    std::vector<int> order;
    for (int i = 0; i < tab->view()->pageCount(); ++i) {
        order.push_back(i);
        if (i == pages.back())
            order.insert(order.end(), pages.begin(), pages.end());
    }
    tab->worker()->edit([order](pdf::Document& d) { pdf::arrangePages(d, order); });
}

void PageActions::move(DocumentTab* tab, const std::vector<int>& pages, int before)
{
    std::vector<int> order;
    const auto chosen = [&](int p) { return std::binary_search(pages.begin(), pages.end(), p); };
    for (int i = 0; i <= tab->view()->pageCount(); ++i) {
        if (i == before)
            order.insert(order.end(), pages.begin(), pages.end());
        if (i < tab->view()->pageCount() && !chosen(i))
            order.push_back(i);
    }
    if (std::is_sorted(order.begin(), order.end()))
        return; // 同じ場所に落とした
    tab->worker()->edit([order](pdf::Document& d) { pdf::arrangePages(d, order); });
}

void PageActions::insertBlank(DocumentTab* tab)
{
    const int page = targets(tab).back();
    const pdf::PageSize size = tab->info()->sizes[size_t(page)];
    tab->worker()->edit([page, size](pdf::Document& d) { pdf::insertBlankPage(d, page + 1, size); });
}

void PageActions::insertFiles(DocumentTab* tab)
{
    const QStringList files = QFileDialog::getOpenFileNames(m_window, tr("入れるファイルを選ぶ"), QFileInfo(tab->path()).absolutePath(),
                                                            tr("PDF と画像 (*.pdf *.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp)"));
    if (!files.isEmpty())
        insert(tab, files, targets(tab).back() + 1, {});
}

void PageActions::replace(DocumentTab* tab)
{
    const std::vector<int> pages = targets(tab);
    const QString file = QFileDialog::getOpenFileName(m_window, tr("差し替えるページのある PDF を選ぶ"), QFileInfo(tab->path()).absolutePath(), tr("PDF ファイル (*.pdf)"));
    if (!file.isEmpty())
        insert(tab, {file}, pages.front(), pages);
}

void PageActions::insert(DocumentTab* tab, const QStringList& files, int at, const std::vector<int>& replaced)
{
    struct Part {
        QString path;
        std::string password;
        std::vector<int> pages;
        std::vector<std::vector<unsigned char>> images;
    };
    std::vector<Part> parts;
    for (const QString& file : files) {
        Part part{file, {}, {}, {}};
        if (isImageFile(file)) {
            QImageReader reader(file);
            reader.setAutoTransform(true);
            QFile raw(file);
            if ((reader.format() == "jpeg" || reader.format() == "png") && raw.open(QIODevice::ReadOnly)) {
                const QByteArray data = raw.readAll();
                part.images.emplace_back(data.begin(), data.end());
            } else {
                for (QImage image = reader.read(); !image.isNull(); image = reader.read()) {
                    QByteArray data;
                    QBuffer buffer(&data);
                    buffer.open(QIODevice::WriteOnly);
                    image.save(&buffer, "PNG");
                    part.images.emplace_back(data.begin(), data.end());
                }
            }
            if (part.images.empty()) {
                QMessageBox::warning(m_window, tr("ページを入れる"), tr("「%1」は読み込めません").arg(QFileInfo(file).fileName()));
                return;
            }
        } else {
            QString password;
            int count = 0;
            if (!askPassword(m_window, m_context, file, &password, &count))
                return;
            part.password = password.toStdString();
            if (count > 1 && files.size() == 1) {
                part.pages = askPages(m_window, tr("ページを入れる"), tr("「%1」から入れるページ：").arg(QFileInfo(file).fileName()), QStringLiteral("1-%1").arg(count), count);
                if (part.pages.empty())
                    return;
            } else {
                for (int i = 0; i < count; ++i)
                    part.pages.push_back(i);
            }
        }
        parts.push_back(std::move(part));
    }
    const pdf::PageSize sheet = tab->info()->sizes[size_t(std::clamp(at - 1, 0, tab->view()->pageCount() - 1))];
    tab->worker()->edit([parts = std::move(parts), at, replaced, sheet](pdf::Document& d) {
        int next = at;
        for (const Part& part : parts) {
            for (const auto& image : part.images)
                pdf::insertImagePage(d, next++, image, sheet);
            if (!part.pages.empty()) {
                pdf::Document source(d.context(), toPath(part.path), part.password);
                pdf::insertPages(d, next, source, part.pages, {});
                next += int(part.pages.size());
            }
        }
        if (!replaced.empty()) {
            std::vector<int> old;
            for (const int p : replaced)
                old.push_back(p < at ? p : p + next - at);
            pdf::deletePages(d, old);
        }
    });
}

void PageActions::extract(DocumentTab* tab)
{
    const int count = tab->view()->pageCount();
    const PageSample s = sample(tab);
    const std::vector<int> chosen = targets(tab);
    const std::vector<int> pages = askPages(m_window, tr("別の PDF に取り出す"), tr("取り出すページ："),
                                            chosen.size() > 1 ? s.initialPages : QString::number(chosen.front() + 1), count);
    if (pages.empty())
        return;
    const QFileInfo original(tab->path());
    QString path = QFileDialog::getSaveFileName(m_window, tr("取り出したページを保存"),
                                                original.absolutePath() + '/' + original.completeBaseName() + tr("_抜粋") + ".pdf", tr("PDF ファイル (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    if (QFileInfo(path) == original) {
        QMessageBox::warning(m_window, tr("別の PDF に取り出す"), tr("元のファイルとは違う名前にしてください"));
        return;
    }
    if (const QString error = tab->perform([pages, path](pdf::Document& d) { pdf::extractPages(d, pages, toPath(path)); }); !error.isEmpty())
        QMessageBox::warning(m_window, tr("取り出せませんでした"), error);
    else
        emit openRequested(path);
}

void PageActions::split(DocumentTab* tab)
{
    const auto split = askSplit(m_window, sample(tab), tab->info()->outline, QFileInfo(tab->path()).absolutePath());
    if (!split)
        return;
    std::vector<std::filesystem::path> paths;
    QStringList existing;
    const int digits = std::max(2, int(QString::number(split->parts.size()).size()));
    for (size_t i = 0; i < split->parts.size(); ++i) {
        const QString path = split->folder + '/' + split->baseName + QStringLiteral("_%1.pdf").arg(int(i) + 1, digits, 10, QChar(u'0'));
        if (QFileInfo::exists(path))
            existing << QFileInfo(path).fileName();
        paths.push_back(toPath(path));
    }
    if (!existing.isEmpty()) {
        QMessageBox::warning(m_window, tr("分割"), tr("同じ名前のファイルがあります。ファイル名かフォルダを変えてください。\n%1").arg(existing.mid(0, 8).join(u'\n')));
        return;
    }
    QTemporaryDir folder;
    const QString copy = folder.filePath("split.pdf");
    if (const QString error = tab->writeCopy(copy); !error.isEmpty()) {
        QMessageBox::warning(m_window, tr("分割"), error);
        return;
    }
    const bool done = runInBackground(m_window, m_context, tr("分割"), tr("分割しています…"), int(paths.size()),
                                      [&, password = tab->password().toStdString()](pdf::Context& context, TaskProgress& progress) {
                                          const pdf::Document source(context, toPath(copy), password);
                                          pdf::splitDocument(source, split->parts, paths, [&](int i) { return progress.step(i); });
                                      });
    if (done)
        QMessageBox::information(m_window, tr("分割"), tr("%1 個のファイルに分けました。\n%2").arg(paths.size()).arg(QDir::toNativeSeparators(split->folder)));
}

void PageActions::crop(DocumentTab* tab)
{
    if (const auto crop = askCrop(m_window, sample(tab)))
        tab->worker()->edit([c = *crop](pdf::Document& d) { pdf::cropPages(d, c.pages, c.margins); });
}

void PageActions::uncrop(DocumentTab* tab)
{
    tab->worker()->edit([pages = targets(tab)](pdf::Document& d) { pdf::uncropPages(d, pages); });
}

void PageActions::draw(DocumentTab* tab, const Overlay& overlay)
{
    std::vector<std::pair<int, pdf::Mark>> marks;
    for (const int page : overlay.pages)
        if (const auto spec = overlay.make(page, tab->info()->sizes[size_t(page)]))
            marks.emplace_back(page, spec->build());
    if (!marks.empty())
        tab->worker()->edit([marks = std::move(marks), behind = overlay.behind](pdf::Document& d) {
            for (const auto& [page, mark] : marks)
                pdf::drawOnPage(d, page, mark, behind);
        });
}

void PageActions::numbers(DocumentTab* tab)
{
    if (const auto overlay = askPageNumbers(m_window, sample(tab)))
        draw(tab, *overlay);
}

void PageActions::background(DocumentTab* tab)
{
    if (const auto overlay = askBackground(m_window, sample(tab)))
        draw(tab, *overlay);
}

void PageActions::watermark(DocumentTab* tab)
{
    if (const auto overlay = askWatermark(m_window, sample(tab)))
        draw(tab, *overlay);
}

} // namespace pagiseal::app
