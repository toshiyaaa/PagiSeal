#include "app/DocumentWorker.h"

#include "core/pdf/BoxFinder.h"

#include <QHashFunctions>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

namespace {

constexpr int kThumbnailPixels = 320; // 長い方の辺

int pixels(double points, double scale) { return std::max(1, int(std::lround(points * scale))); }

} // namespace

size_t qHash(const TileKey& k, size_t seed)
{
    return qHashMulti(seed, k.page, k.scale, k.rotation, k.column, k.row);
}

std::filesystem::path toPath(const QString& path) { return std::filesystem::path(path.toStdU16String()); }

DocumentWorker::DocumentWorker(const pdf::Context& context, const QString& path, QObject* parent)
    : QObject(parent), m_context(context.clone()), m_path(path)
{
    m_thread = std::thread([this] { run(); });
}

DocumentWorker::~DocumentWorker()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
        m_cancel.request();
    }
    m_wake.notify_all();
    m_thread.join();
}

void DocumentWorker::open(const QString& password)
{
    {
        std::lock_guard lock(m_mutex);
        m_password = password;
        m_openRequested = true;
    }
    m_wake.notify_all();
}

void DocumentWorker::setWantedTiles(std::vector<TileKey> tiles)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_rendering) {
            const auto it = std::find(tiles.begin(), tiles.end(), m_current);
            if (it == tiles.end())
                m_cancel.request();
            else if (!m_cancel.requested())
                tiles.erase(it);
        }
        m_tiles.assign(tiles.begin(), tiles.end());
    }
    m_wake.notify_all();
}

void DocumentWorker::setWantedText(std::vector<int> pages)
{
    {
        std::lock_guard lock(m_mutex);
        m_text.assign(pages.begin(), pages.end());
    }
    m_wake.notify_all();
}

void DocumentWorker::setWantedThumbnails(std::vector<int> pages)
{
    {
        std::lock_guard lock(m_mutex);
        m_thumbnails.assign(pages.begin(), pages.end());
    }
    m_wake.notify_all();
}

int DocumentWorker::search(const QString& text, int firstPage)
{
    int id = 0;
    {
        std::lock_guard lock(m_mutex);
        id = ++m_searchId;
        m_searchText = text;
        m_searchDone = 0;
        m_searchFirst = firstPage;
        m_searching = !text.isEmpty();
    }
    m_wake.notify_all();
    return id;
}

void DocumentWorker::run()
{
    int foldedId = 0;
    pdf::FoldedText needle;
    for (;;) {
        std::unique_lock lock(m_mutex);
        m_wake.wait(lock, [&] {
            return m_stop || m_openRequested
                || (m_document && (!m_tasks.empty() || !m_tiles.empty() || !m_text.empty() || !m_thumbnails.empty() || m_searching || m_markPage >= 0));
        });
        if (m_stop)
            break;
        if (m_openRequested) {
            m_openRequested = false;
            lock.unlock();
            openDocument();
        } else if (!m_tasks.empty()) {
            const std::function<void()> task = std::move(m_tasks.front());
            m_tasks.pop_front();
            lock.unlock();
            task();
        } else if (!m_tiles.empty()) {
            const TileKey key = m_tiles.front();
            m_tiles.pop_front();
            m_current = key;
            m_rendering = true;
            m_cancel.reset();
            lock.unlock();
            const QImage image = renderTile(key);
            lock.lock();
            m_rendering = false;
            const bool cancelled = m_cancel.requested();
            lock.unlock();
            if (!cancelled)
                emit tileReady(key, image);
        } else if (!m_text.empty()) {
            const int page = m_text.front();
            m_text.pop_front();
            lock.unlock();
            emit textReady(page, readText(page));
        } else if (!m_thumbnails.empty()) {
            const int page = m_thumbnails.front();
            m_thumbnails.pop_front();
            lock.unlock();
            emit thumbnailReady(page, renderThumbnail(page));
        } else if (m_markPage >= 0) {
            const int page = m_markPage;
            const bool last = page >= int(m_sizes.size()) - 1;
            m_markPage = last ? -1 : page + 1;
            lock.unlock();
            if (page == 0)
                m_marks.clear();
            try {
                if (page < int(m_sizes.size()))
                    for (pdf::MarkInfo& mark : pdf::listMarks(*m_document, page))
                        m_marks.emplace_back(page, std::move(mark));
            } catch (const std::exception&) {
            }
            if (last)
                emit marksCollected(m_marks);
        } else {
            // 検索は 1 ページずつ進め、間に表示の処理を入れる
            const int id = m_searchId;
            const int total = int(m_sizes.size());
            const int page = total ? (m_searchFirst + m_searchDone) % total : 0;
            const QString text = m_searchText;
            const int done = ++m_searchDone;
            m_searching = done < total;
            lock.unlock();
            if (id != foldedId) {
                needle = pdf::foldForSearch(text.toStdU32String());
                foldedId = id;
            }
            if (total) {
                const std::vector<SearchHit> hits = searchPage(page, needle);
                if (!hits.empty())
                    emit searchResult(id, hits);
            }
            emit searchProgress(id, done, total);
        }
    }
    m_document.reset();
}

std::shared_ptr<DocumentInfo> DocumentWorker::readInfo()
{
    auto info = std::make_shared<DocumentInfo>();
    info->sizes = m_document->pageSizes();
    info->pageIds = m_document->pageIds();
    info->signedDocument = m_document->hasSignature();
    info->unsupportedForm = pdf::hasXfa(*m_document);
    info->encrypted = m_document->isEncrypted();
    info->repaired = m_document->wasRepaired();
    try {
        info->outline = m_document->outline();
    } catch (const std::exception&) {
        // しおりが壊れていても、本文は開く
    }
    m_sizes = info->sizes;
    m_pageIds = info->pageIds;
    return info;
}

void DocumentWorker::addTask(std::function<void()> task, bool redraws)
{
    {
        std::lock_guard lock(m_mutex);
        m_tasks.push_back(std::move(task));
        if (redraws && m_rendering) // 描いている途中のものは、どうせ描き直しになる
            m_cancel.request();
    }
    m_wake.notify_all();
}

void DocumentWorker::change(const std::function<void(pdf::Document&)>& f)
{
    const std::vector<pdf::PageSize> sizes = m_sizes;
    const std::vector<int> ids = m_pageIds;
    try {
        f(*m_document);
    } catch (const std::exception& e) {
        emit editFailed(QString::fromUtf8(e.what()));
        return;
    }
    std::shared_ptr<const DocumentInfo> info = readInfo();
    const bool changed = sizes != m_sizes || ids != m_pageIds;
    if (changed) {
        std::lock_guard lock(m_mutex);
        m_searching = false; // ページの番号が変わった。画面側が探し直す
    }
    emit edited(std::move(info), changed);
    reportState();
}

void DocumentWorker::reportState()
{
    const size_t position = size_t(m_document->historyPosition());
    const int revision = position < m_revisions.size() ? m_revisions[position] : -1;
    emit stateChanged({m_document->canUndo(), m_document->canRedo(), revision != m_savedRevision});
}

void DocumentWorker::edit(std::function<void(pdf::Document&)> f)
{
    addTask([this, f = std::move(f)] {
        change([&](pdf::Document& d) {
            const int before = d.historyPosition();
            d.operation("Edit", [&] { f(d); });
            const int now = d.historyPosition();
            if (now == before)
                return; // 何も変わらなかった
            m_revisions.resize(size_t(now));
            m_revisions.push_back(++m_lastRevision);
        });
    }, true);
}

void DocumentWorker::addMark(int page, pdf::Mark mark)
{
    edit([this, page, mark = std::move(mark)](pdf::Document& d) {
        const int id = pdf::addMark(d, page, mark);
        emit markAdded(page, id);
    });
}

void DocumentWorker::renderSlide(int page, QSize box, int rotation)
{
    addTask([this, page, box, rotation] {
        QImage image;
        if (page < int(m_sizes.size())) {
            const pdf::PageSize size = m_sizes[size_t(page)];
            const bool sideways = rotation % 180 != 0;
            const double w = sideways ? size.height : size.width, h = sideways ? size.width : size.height;
            const double scale = std::min(box.width() / w, box.height() / h);
            image = QImage(std::max(1, int(std::lround(w * scale))), std::max(1, int(std::lround(h * scale))), QImage::Format_RGB888);
            image.fill(Qt::white);
            try {
                m_document->renderArea(page, {float(scale), rotation, 0, 0, image.width(), image.height()}, image.bits(), int(image.bytesPerLine()));
            } catch (const std::exception&) { // 描けないページは白いまま見せる
            }
            image = image.convertToFormat(QImage::Format_RGB32);
        }
        emit slideReady(page, box, image);
    }, false);
}

void DocumentWorker::findBox(int page, QPointF at)
{
    addTask([this, page, at] {
        QRectF box;
        try {
            if (const auto r = pdf::findBox(*m_document, page, {float(at.x()), float(at.y())}))
                box = QRectF(QPointF(r->x0, r->y0), QPointF(r->x1, r->y1));
        } catch (const std::exception&) { // 読めないページでは、枠に合わせないだけにする
        }
        emit boxFound(box);
    }, false);
}

void DocumentWorker::collectMarks()
{
    {
        std::lock_guard lock(m_mutex);
        m_markPage = 0;
    }
    m_wake.notify_all();
}

void DocumentWorker::undo()
{
    addTask([this] {
        if (m_document->canUndo())
            change([](pdf::Document& d) { d.undo(); });
    }, true);
}

void DocumentWorker::redo()
{
    addTask([this] {
        if (m_document->canRedo())
            change([](pdf::Document& d) { d.redo(); });
    }, true);
}

void DocumentWorker::save(const QString& path)
{
    addTask([this, path] {
        try {
            m_document->saveAs(toPath(path));
            m_savedRevision = m_revisions[size_t(m_document->historyPosition())];
            reportState();
            emit saved(path);
        } catch (const std::exception& e) {
            emit saveFailed(QString::fromUtf8(e.what()));
        }
    }, false);
}

void DocumentWorker::perform(std::function<void(pdf::Document&)> task)
{
    addTask([this, task = std::move(task)] {
        QString error;
        try {
            task(*m_document);
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        emit performed(error);
    }, false);
}

void DocumentWorker::copyTo(const QString& path)
{
    addTask([this, path] {
        QString error;
        try {
            m_document->writeCopy(toPath(path));
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        emit copied(path, error);
    }, false);
}

void DocumentWorker::openDocument()
{
    QString password;
    {
        std::lock_guard lock(m_mutex);
        password = m_password;
    }
    try {
        m_document = std::make_unique<pdf::Document>(*m_context, toPath(m_path), password.toStdString());
        std::shared_ptr<DocumentInfo> info = readInfo();
        if (m_sizes.empty())
            throw std::runtime_error("no pages");
        m_revisions = {0};
        m_lastRevision = m_savedRevision = 0;
        emit opened(std::move(info));
        reportState();
    } catch (const pdf::PasswordError& e) {
        m_document.reset();
        emit openFailed(true, QString::fromUtf8(e.what()));
    } catch (const std::exception& e) {
        m_document.reset();
        emit openFailed(false, QString::fromUtf8(e.what()));
    }
}

// 描けないページは、空の画像を返す（画面では、表示できないことを示す）
QImage DocumentWorker::renderTile(const TileKey& key)
{
    if (key.page >= int(m_sizes.size()))
        return {};
    const double scale = key.scale / 10000.0;
    const pdf::PageSize size = m_sizes[size_t(key.page)];
    const bool sideways = key.rotation % 180 != 0;
    const int width = pixels(sideways ? size.height : size.width, scale);
    const int height = pixels(sideways ? size.width : size.height, scale);
    pdf::RenderArea area{float(scale), key.rotation, key.column * kTileSize, key.row * kTileSize, 0, 0};
    area.width = std::min(kTileSize, width - area.x);
    area.height = std::min(kTileSize, height - area.y);
    if (area.width <= 0 || area.height <= 0)
        return {};
    QImage image(area.width, area.height, QImage::Format_RGB888);
    try {
        if (!m_document->renderArea(key.page, area, image.bits(), int(image.bytesPerLine()), &m_cancel))
            return {};
    } catch (const std::exception&) {
        return {};
    }
    return image.convertToFormat(QImage::Format_RGB32);
}

QImage DocumentWorker::renderThumbnail(int page)
{
    if (page >= int(m_sizes.size()))
        return {};
    const pdf::PageSize size = m_sizes[size_t(page)];
    const double scale = kThumbnailPixels / double(std::max(size.width, size.height));
    QImage image(pixels(size.width, scale), pixels(size.height, scale), QImage::Format_RGB888);
    try {
        m_document->renderArea(page, {float(scale), 0, 0, 0, image.width(), image.height()}, image.bits(),
                               int(image.bytesPerLine()));
    } catch (const std::exception&) {
        return {};
    }
    return image.convertToFormat(QImage::Format_RGB32);
}

std::shared_ptr<const PageText> DocumentWorker::readText(int page)
{
    auto text = std::make_shared<PageText>();
    try {
        text->chars = m_document->textChars(page);
        text->links = m_document->links(page);
        text->marks = pdf::listMarks(*m_document, page);
        text->fields = pdf::listFields(*m_document, page);
        if (m_content) {
            text->lines = pdf::listLines(*m_document, page);
            text->images = pdf::listImages(*m_document, page);
        }
    } catch (const std::exception&) {
        // 読めないページは、文字のないページとして扱う
    }
    return text;
}

std::vector<SearchHit> DocumentWorker::searchPage(int page, const pdf::FoldedText& needle)
{
    std::vector<SearchHit> hits;
    std::vector<pdf::TextChar> chars;
    try {
        chars = m_document->textChars(page);
    } catch (const std::exception&) {
        return hits;
    }
    const auto text = [&](int first, int last) {
        std::u32string s;
        for (int i = std::max(0, first); i <= last && i < int(chars.size()); ++i)
            s.append(1, chars[size_t(i)].code).append(chars[size_t(i)].lineEnd ? 1 : 0, U' ');
        return QString::fromStdU32String(s);
    };
    for (const pdf::TextMatch& m : pdf::findText(pdf::foldForSearch(chars), needle)) {
        SearchHit hit;
        hit.page = page;
        for (int i = m.first; i <= m.last; ++i)
            hit.quads.push_back(chars[size_t(i)].quad);
        hit.before = text(m.first - 8, m.first - 1);
        hit.match = text(m.first, m.last);
        hit.after = text(m.last + 1, m.last + 24);
        hits.push_back(std::move(hit));
    }
    return hits;
}

} // namespace pagiseal::app
