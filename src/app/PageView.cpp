#include "app/PageView.h"


#include "app/ColorButton.h"
#include "app/EditLayer.h"
#include "app/ImageFile.h"
#include "app/InputEdit.h"
#include "app/MarkLayer.h"
#include "app/Setup.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"

#include <QAbstractSpinBox>
#include <QComboBox>
#include <QLineEdit>
#include <QTextEdit>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMimeData>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QFontComboBox>
#include <QInputMethod>
#include <QToolButton>
#include <QFontDatabase>
#include <QDoubleSpinBox>
#include <QPlainTextEdit>
#include <QScrollBar>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

namespace {

constexpr double kMinZoom = 0.1;
constexpr double kMaxZoom = 32;
constexpr double kPointsToPixels = 96.0 / 72.0;
constexpr int kTileCacheMegabytes = 256;
constexpr const char* kMarkFormat = "application/x-pagiseal-mark";

QPolygonF polygon(const fz_quad& q)
{
    return QPolygonF({{q.ul.x, q.ul.y}, {q.ur.x, q.ur.y}, {q.lr.x, q.lr.y}, {q.ll.x, q.ll.y}});
}

double distance(const QRectF& r, QPointF p)
{
    const double dx = std::max({r.left() - p.x(), 0.0, p.x() - r.right()});
    const double dy = std::max({r.top() - p.y(), 0.0, p.y() - r.bottom()});
    return dx + dy * 4; // 同じ行の文字を優先する
}

} // namespace

PageView::PageView(QWidget* parent) : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    // 幅に合わせる表示で、バーの有無が切り替わり続けないよう、いつも出しておく
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    m_tiles.setMaxCost(kTileCacheMegabytes * 1024);
    m_thumbnails.setMaxCost(200);
    // 届いた結果をすべて受け取ってから、足りないものを頼む
    m_requestTimer.setSingleShot(true);
    m_requestTimer.setInterval(0);
    connect(&m_requestTimer, &QTimer::timeout, this, &PageView::requestVisible);
    m_marks = new MarkLayer(this);
    connect(m_marks, &MarkLayer::changed, viewport(), qOverload<>(&QWidget::update));
    connect(m_marks, &MarkLayer::textRequested, this, &PageView::startInput);
    m_inputFont = new QFontComboBox;
    m_inputFont->setWritingSystem(QFontDatabase::Japanese);
    m_inputFont->setEditable(false);
    m_format = new TextFormatBar(m_inputFont, this);
    connect(this, &QObject::destroyed, m_format, &QObject::deleteLater); // 出すときに、ウィンドウの子にする
    connect(m_inputFont, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) { changeInputStyle([&](auto& s) { s.font = f.family(); }); });
    connect(m_format->size(), &QDoubleSpinBox::valueChanged, this, [this](double v) { changeInputStyle([&](auto& s) { s.fontSize = v; }); });
    connect(m_format->bold(), &QToolButton::toggled, this, [this](bool on) { changeInputStyle([&](auto& s) { s.bold = on; }); });
    connect(m_format->color(), &ColorButton::colorChosen, this, [this](const QColor& c) { changeInputStyle([&](auto& s) { s.color = c; }); });
    connect(m_format->writing(), &WritingSwitch::changed, this, [this](bool on) { changeInputStyle([&](auto& s) { s.vertical = on; }); });
    connect(m_format, &TextFormatBar::finished, this, &PageView::finishInput);
    connect(m_format, &TextFormatBar::moved, this, [this](QPoint delta) {
        if (m_input) {
            m_input->corner += pageDelta(m_input->page, delta);
            placeInput();
        }
    });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) { focusMoved(now); });
    m_edit = new EditLayer(this);
    connect(m_edit, &EditLayer::changed, viewport(), qOverload<>(&QWidget::update));
    connect(m_edit, &EditLayer::modeChanged, this, [this] {
        m_marks->setTool(Tool::Select);
        m_marks->clearSelection();
        m_selection.reset();
        setHandTool(false);
        for (const int page : m_text.keys()) // 行と画像は、編集のときだけ調べてある
            m_staleText.insert(page);
        emit selectionChanged();
        m_requestTimer.start();
    });
    connect(m_marks, &MarkLayer::toolChanged, this, [this] {
        setHandTool(false);
        if (m_marks->tool() != Tool::Select)
            m_edit->setMode(EditMode::View);
    });
    qApp->installEventFilter(this); // ボタンなどにフォーカスがあっても、スペースキーで紙面をつかめるようにする
    m_autoScroll.setInterval(30);
    connect(&m_autoScroll, &QTimer::timeout, this, [this] {
        const QPoint p = m_lastMouse;
        const int h = viewportPixels().height(), w = viewportPixels().width();
        const int dy = p.y() < 0 ? p.y() : std::max(0, p.y() - h);
        const int dx = p.x() < 0 ? p.x() : std::max(0, p.x() - w);
        verticalScrollBar()->setValue(verticalScrollBar()->value() + dy / 2);
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + dx / 2);
        if (const auto caret = caretAt(p, true); caret && m_selection) {
            m_selection->head = *caret;
            viewport()->update();
        }
    });
}

void PageView::setDocument(DocumentWorker* worker, std::shared_ptr<const DocumentInfo> info)
{
    m_worker = worker;
    m_info = std::move(info);
    m_marks->setWorker(worker);
    m_edit->setWorker(worker);
    connect(worker, &DocumentWorker::tileReady, this, [this](const TileKey& key, const QImage& image) {
        m_staleTiles.remove(key);
        m_tiles.insert(key, new QImage(image), std::max(1, int(image.sizeInBytes() / 1024)));
        viewport()->update();
        m_requestTimer.start();
    });
    connect(worker, &DocumentWorker::textReady, this, [this](int page, std::shared_ptr<const PageText> text) {
        m_staleText.remove(page);
        m_marks->marksLoaded(page, text->marks);
        m_edit->pageLoaded(page, *text);
        m_text.insert(page, std::move(text));
        viewport()->update();
        if (m_copyWhenReady)
            copySelection();
        m_requestTimer.start();
    });
    relayout();
    if (m_fit != Fit::None)
        setFit(m_fit);
    scrollTo({0, 0, 0}, {0, theme::kPageMargin});
    viewChanged();
}

void PageView::documentEdited(std::shared_ptr<const DocumentInfo> info, bool pagesChanged)
{
    for (const TileKey& key : m_tiles.keys())
        m_staleTiles.insert(key);
    for (const int page : m_text.keys())
        m_staleText.insert(page);
    for (const int page : m_thumbnails.keys())
        m_staleThumbnails.insert(page);
    if (!pagesChanged) {
        m_info = std::move(info);
    } else {
        // ページの並びが変わったので、前の控えは使えない
        const int page = m_page;
        finishInput();
        m_marks->forgetPages();
        m_edit->forgetPages();
        m_tiles.clear();
        m_text.clear();
        m_thumbnails.clear();
        m_staleTiles.clear();
        m_staleText.clear();
        m_staleThumbnails.clear();
        m_selection.reset();
        m_back.clear();
        m_forward.clear();
        m_matches.clear();
        m_matchesOnPage.clear();
        m_currentMatch = -1;
        // 見ていたページを、並べ替えのあとも追いかける
        const int id = page < pageCount() ? m_info->pageIds[size_t(page)] : 0;
        m_info = std::move(info);
        const auto& ids = m_info->pageIds;
        const auto found = std::find(ids.begin(), ids.end(), id);
        const int target = found != ids.end() ? int(found - ids.begin()) : std::min(page, pageCount() - 1);
        m_page = std::clamp(m_page, 0, pageCount() - 1);
        relayout();
        if (m_fit != Fit::None)
            setFit(m_fit);
        if (target != page || m_page != target)
            verticalScrollBar()->setValue(m_layout.page(target).top() - int(theme::kPageMargin * devicePixelRatioF()));
        emit selectionChanged();
        emit historyChanged();
        emit pageChanged(m_page);
    }
    viewChanged();
}

QSizeF PageView::pageSize(int page) const
{
    const pdf::PageSize s = m_info->sizes[size_t(page)];
    return {s.width, s.height};
}

QPointF PageView::viewportPoint(int page, QPointF at) const
{
    return (m_layout.fromPage(page).map(at) - origin()) / devicePixelRatioF();
}

QPointF PageView::pageDelta(int page, QPointF delta) const
{
    const QTransform t = m_layout.fromPage(page);
    return QTransform(t.m11(), t.m12(), t.m21(), t.m22(), 0, 0).inverted().map(delta * devicePixelRatioF());
}

QPointF PageView::pointOn(int page, QPoint p) const
{
    return m_layout.fromPage(page).inverted().map(QPointF(origin() + p));
}

QPoint PageView::toPixels(QPointF p) const { return (p * devicePixelRatioF()).toPoint(); }

QSize PageView::viewportPixels() const { return (QSizeF(viewport()->size()) * devicePixelRatioF()).toSize(); }

QPoint PageView::origin() const { return {horizontalScrollBar()->value(), verticalScrollBar()->value()}; }

void PageView::relayout()
{
    if (!m_info)
        return;
    m_scaleKey = std::max(1, int(std::lround(m_zoom * kPointsToPixels * devicePixelRatioF() * 10000)));
    m_layout.update(m_info->sizes, m_options, pixelScale(), viewportPixels().width(),
                    int(std::lround(theme::kPageMargin * devicePixelRatioF())));
    updateScrollBars();
}

void PageView::updateScrollBars()
{
    const QSize view = viewportPixels(), all = m_layout.size();
    horizontalScrollBar()->setPageStep(view.width());
    horizontalScrollBar()->setSingleStep(int(40 * devicePixelRatioF()));
    horizontalScrollBar()->setRange(0, std::max(0, all.width() - view.width()));
    verticalScrollBar()->setPageStep(view.height());
    verticalScrollBar()->setSingleStep(int(40 * devicePixelRatioF()));
    verticalScrollBar()->setRange(0, std::max(0, all.height() - view.height()));
}

PageView::Position PageView::positionAt(QPoint p) const
{
    const QPoint at = origin() + p;
    int page = m_layout.pageAt(at.y());
    const auto [first, last] = m_layout.pagesBetween(at.y(), at.y());
    for (int i = first; i <= last; ++i)
        if (m_layout.page(i).contains(at))
            page = i;
    const QPointF local = m_layout.fromPage(page).inverted().map(QPointF(at));
    return {page, local.x(), local.y()};
}

void PageView::scrollTo(const Position& position, QPoint p)
{
    if (!m_info)
        return;
    const QPointF at = m_layout.fromPage(position.page).map(QPointF(position.x, position.y));
    horizontalScrollBar()->setValue(int(std::lround(at.x())) - p.x());
    verticalScrollBar()->setValue(int(std::lround(at.y())) - p.y());
}

void PageView::applyScale(double zoom, QPoint fixed)
{
    const Position keep = m_info ? positionAt(fixed) : Position{};
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (m_info) {
        relayout();
        scrollTo(keep, fixed);
        placeInput();
        m_edit->placeInput();
        viewChanged();
    }
    emit zoomChanged();
}

void PageView::setZoom(double zoom)
{
    m_fit = Fit::None;
    applyScale(zoom, {viewportPixels().width() / 2, viewportPixels().height() / 2});
}

void PageView::zoomStep(int direction)
{
    static constexpr double kSteps[] = {0.1,  0.25, 0.33, 0.5, 0.67, 0.75, 0.9, 1,  1.1, 1.25,
                                        1.5,  1.75, 2,    2.5, 3,    4,    6,   8,  12,  16, 24, 32};
    double next = m_zoom;
    if (direction > 0) {
        for (const double s : kSteps)
            if (s > m_zoom * 1.005) {
                next = s;
                break;
            }
    } else {
        for (const double s : kSteps)
            if (s < m_zoom * 0.995)
                next = s;
    }
    setZoom(next);
}

void PageView::setFit(Fit fit)
{
    m_fit = fit;
    if (!m_info || fit == Fit::None) {
        emit zoomChanged();
        return;
    }
    const int margin = int(std::lround(theme::kPageMargin * devicePixelRatioF()));
    const double scale = PageLayout::fitScale(m_info->sizes, m_options, m_page, viewportPixels(), margin,
                                              fit == Fit::Page);
    const int page = m_page;
    applyScale(scale / (kPointsToPixels * devicePixelRatioF()), {viewportPixels().width() / 2, 0});
    if (fit == Fit::Page) {
        verticalScrollBar()->setValue(m_layout.page(page).top() - margin);
        viewChanged();
    }
}

void PageView::setOptions(const LayoutOptions& options)
{
    if (m_options == options)
        return;
    const int page = m_page;
    const bool turned = m_options.rotation != options.rotation;
    m_options = options;
    if (!m_info)
        return;
    if (turned)
        m_tiles.clear();
    relayout();
    if (m_fit != Fit::None)
        setFit(m_fit);
    verticalScrollBar()->setValue(m_layout.page(page).top() - int(theme::kPageMargin * devicePixelRatioF()));
    viewChanged();
}

void PageView::remember()
{
    m_back.push_back(positionAt({viewportPixels().width() / 2, 0}));
    if (m_back.size() > 100)
        m_back.erase(m_back.begin());
    m_forward.clear();
    emit historyChanged();
}

void PageView::goToPage(int page, float y)
{
    if (!m_info)
        return;
    page = std::clamp(page, 0, pageCount() - 1);
    remember();
    const int margin = int(std::lround(theme::kPageMargin * devicePixelRatioF()));
    if (y > 0 && m_options.rotation == 0) {
        const QPointF at = m_layout.fromPage(page).map(QPointF(0, y));
        verticalScrollBar()->setValue(int(at.y()) - margin);
    } else {
        verticalScrollBar()->setValue(m_layout.page(page).top() - margin);
    }
    viewChanged();
}

void PageView::goBack()
{
    if (m_back.empty())
        return;
    const QPoint top{viewportPixels().width() / 2, 0};
    m_forward.push_back(positionAt(top));
    const Position p = m_back.back();
    m_back.pop_back();
    scrollTo(p, top);
    emit historyChanged();
}

void PageView::goForward()
{
    if (m_forward.empty())
        return;
    const QPoint top{viewportPixels().width() / 2, 0};
    m_back.push_back(positionAt(top));
    const Position p = m_forward.back();
    m_forward.pop_back();
    scrollTo(p, top);
    emit historyChanged();
}

// ---- 表示に必要なものを頼む

void PageView::viewChanged()
{
    if (!m_info)
        return;
    // 一番下まで動かしたときは、最後のページを今のページにする
    const QScrollBar* bar = verticalScrollBar();
    const int middle = origin().y() + viewportPixels().height() / 3;
    const int page = bar->maximum() > 0 && bar->value() == bar->maximum() ? pageCount() - 1 : m_layout.pageAt(middle);
    if (page != m_page) {
        m_page = page;
        emit pageChanged(page);
    }
    viewport()->update();
    m_requestTimer.start();
}

std::vector<TileKey> PageView::tilesIn(const QRect& area) const
{
    std::vector<TileKey> keys;
    const auto [first, last] = m_layout.pagesBetween(area.top(), area.bottom());
    for (int page = first; page <= last; ++page) {
        const QRect r = m_layout.page(page) & area;
        if (r.isEmpty())
            continue;
        const QPoint top = m_layout.page(page).topLeft();
        const int bottom = (r.bottom() - top.y()) / kTileSize, right = (r.right() - top.x()) / kTileSize;
        for (int row = (r.top() - top.y()) / kTileSize; row <= bottom; ++row)
            for (int column = (r.left() - top.x()) / kTileSize; column <= right; ++column)
                keys.push_back({page, m_scaleKey, m_options.rotation, column, row});
    }
    return keys;
}

void PageView::requestVisible()
{
    if (!m_worker || !m_info)
        return;
    const QRect visible(origin(), viewportPixels());
    std::vector<TileKey> wanted;
    const auto add = [&](const QRect& area) {
        for (const TileKey& key : tilesIn(area))
            if (needsTile(key) && std::find(wanted.begin(), wanted.end(), key) == wanted.end())
                wanted.push_back(key);
    };
    add(visible);
    // 次に見える部分を先に描いておく。大きく拡大しているときは、量が増えすぎるため行わない
    if (m_zoom <= 4)
        add(visible.adjusted(0, -visible.height() / 2, 0, visible.height()));
    const std::vector<TileKey> now = tilesIn(visible);
    if (std::none_of(now.begin(), now.end(), [this](const TileKey& key) { return needsTile(key); }))
        m_marks->pageRedrawn();
    m_worker->setWantedTiles(std::move(wanted));

    const auto [first, last] = m_layout.pagesBetween(visible.top(), visible.bottom());
    std::vector<int> text, thumbnails;
    for (int page = first; page <= last; ++page) {
        if (needsText(page))
            text.push_back(page);
        if (!m_thumbnails.contains(page) || m_staleThumbnails.contains(page))
            thumbnails.push_back(page);
    }
    if (m_copyWhenReady && m_selection) {
        const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
        for (int page = from.page; page <= to.page; ++page)
            if (!m_text.contains(page) && std::find(text.begin(), text.end(), page) == text.end())
                text.push_back(page);
    }
    m_worker->setWantedText(std::move(text));
    emit thumbnailsWanted(thumbnails);
}

QImage PageView::preview(int page) const
{
    const QImage* image = m_thumbnails.object(page);
    return image ? *image : QImage();
}

bool PageView::isComplete() const
{
    if (!m_info || m_requestTimer.isActive())
        return false;
    const QRect visible(origin(), viewportPixels());
    for (const TileKey& key : tilesIn(visible))
        if (needsTile(key))
            return false;
    const auto [first, last] = m_layout.pagesBetween(visible.top(), visible.bottom());
    for (int page = first; page <= last; ++page)
        if (needsText(page))
            return false;
    return true;
}

void PageView::setThumbnail(int page, const QImage& image)
{
    m_staleThumbnails.remove(page);
    m_thumbnails.insert(page, new QImage(image));
    viewport()->update();
}

// ---- 描画

void PageView::paintEvent(QPaintEvent*)
{
    QPainter painter(viewport());
    const theme::Colors& c = theme::colors();
    painter.fillRect(viewport()->rect(), c.canvas);
    if (!m_info)
        return;
    painter.scale(1 / devicePixelRatioF(), 1 / devicePixelRatioF());
    painter.translate(-origin());
    const QRect visible(origin(), viewportPixels());
    const auto [first, last] = m_layout.pagesBetween(visible.top(), visible.bottom());
    for (int page = first; page <= last; ++page)
        drawPage(painter, page, visible);
}

void PageView::drawPage(QPainter& painter, int page, const QRect& visible)
{
    const theme::Colors& c = theme::colors();
    const QRect r = m_layout.page(page);
    if (!r.intersects(visible))
        return;
    painter.setPen(c.pageEdge);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(r.adjusted(-1, -1, 0, 0));
    painter.fillRect(r, Qt::white);

    bool failed = false, placeholder = false;
    for (const TileKey& key : tilesIn(visible)) {
        if (key.page != page)
            continue;
        const QImage* image = m_tiles.object(key);
        if (!image && !placeholder) {
            placeholder = true;
            if (const QImage* preview = m_thumbnails.object(page); preview && !preview->isNull()) {
                painter.save();
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.setClipRect(r & visible);
                painter.setTransform(m_layout.fromPage(page) * painter.transform());
                const pdf::PageSize s = m_info->sizes[size_t(page)];
                painter.drawImage(QRectF(0, 0, s.width, s.height), *preview);
                painter.restore();
            }
        }
    }
    for (const TileKey& key : tilesIn(visible)) {
        if (key.page != page)
            continue;
        const QImage* image = m_tiles.object(key);
        if (image && image->isNull())
            failed = true;
        else if (image)
            painter.drawImage(r.topLeft() + QPoint(key.column, key.row) * kTileSize, *image);
    }
    if (failed) {
        painter.save();
        QFont font = this->font();
        font.setPixelSize(int(15 * devicePixelRatioF()));
        painter.setFont(font);
        painter.setPen(Qt::darkGray);
        painter.drawText(r & visible, Qt::AlignCenter | Qt::TextWordWrap, tr("このページは壊れているため、表示できません"));
        painter.restore();
    }

    for (const int index : m_matchesOnPage.value(page))
        fillQuads(painter, page, m_matches[size_t(index)].quads, index == m_currentMatch ? c.currentMatch : c.match);

    if (m_selection) {
        const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
        const auto text = m_text.value(page);
        if (text && page >= from.page && page <= to.page) {
            const int begin = page == from.page ? from.index : 0;
            const int end = page == to.page ? to.index : int(text->chars.size()) - 1;
            std::vector<fz_quad> quads;
            for (int i = begin; i <= end && i < int(text->chars.size()); ++i)
                quads.push_back(text->chars[size_t(i)].quad);
            fillQuads(painter, page, quads, c.selection);
        }
    }

    painter.save();
    painter.setClipRect(r.adjusted(-30, -30, 30, 30) & visible);
    painter.setTransform(m_layout.fromPage(page) * painter.transform());
    m_edit->paint(painter, page, pixelScale());
    m_marks->paint(painter, page, pixelScale());
    painter.restore();
}

void PageView::fillQuads(QPainter& painter, int page, const std::vector<fz_quad>& quads, const QColor& color)
{
    const QTransform map = m_layout.fromPage(page);
    // 重なった部分が濃くならないよう、1 つの図形にまとめてから塗る
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    for (const fz_quad& q : quads)
        path.addRect(map.map(polygon(q)).boundingRect());
    painter.save();
    painter.setCompositionMode(QPainter::CompositionMode_Multiply);
    painter.fillPath(path, color);
    painter.restore();
}

// ---- 検索

void PageView::setMatches(const std::vector<SearchHit>& hits)
{
    m_matches.clear();
    m_matchesOnPage.clear();
    m_currentMatch = -1;
    addMatches(hits);
}

void PageView::addMatches(const std::vector<SearchHit>& hits)
{
    for (const SearchHit& hit : hits) {
        m_matchesOnPage[hit.page].push_back(int(m_matches.size()));
        m_matches.push_back(hit);
    }
    viewport()->update();
}

void PageView::showMatch(int index)
{
    if (index < 0 || index >= int(m_matches.size()))
        return;
    m_currentMatch = index;
    const SearchHit& hit = m_matches[size_t(index)];
    const QRect box = m_layout.fromPage(hit.page).map(polygon(hit.quads.front())).boundingRect().toAlignedRect();
    const int edge = int(60 * devicePixelRatioF());
    const QRect comfortable = QRect(origin(), viewportPixels()).adjusted(edge, edge, -edge, -edge);
    if (!comfortable.contains(box)) {
        remember();
        verticalScrollBar()->setValue(box.center().y() - viewportPixels().height() / 3);
        if (box.left() < origin().x() || box.right() > origin().x() + viewportPixels().width())
            horizontalScrollBar()->setValue(box.center().x() - viewportPixels().width() / 2);
    }
    viewChanged();
}

// ---- 文字の選択

std::optional<PageView::Caret> PageView::caretAt(QPoint p, bool nearest) const
{
    const QPoint at = origin() + p;
    const Position position = positionAt(p);
    int page = position.page;
    if (nearest && !m_layout.page(page).contains(at)) {
        // 見開きで、ページの外を指しているときは、横に近い方のページにする
        const auto [first, last] = m_layout.pagesBetween(at.y(), at.y());
        for (int i = first; i <= last; ++i)
            if (std::abs(m_layout.page(i).center().x() - at.x()) < std::abs(m_layout.page(page).center().x() - at.x()))
                page = i;
    }
    const auto text = m_text.value(page);
    if (!text)
        return std::nullopt;
    const QPointF local = m_layout.fromPage(page).inverted().map(QPointF(at));
    int best = -1;
    double bestDistance = nearest ? 1e12 : 2;
    for (int i = 0; i < int(text->chars.size()); ++i) {
        const double d = distance(polygon(text->chars[size_t(i)].quad).boundingRect(), local);
        if (d < bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    if (best < 0)
        return std::nullopt;
    return Caret{page, best};
}

const pdf::Link* PageView::linkAt(QPoint p) const
{
    if (!m_info)
        return nullptr;
    const Position position = positionAt(p);
    const auto text = m_text.constFind(position.page);
    if (text == m_text.constEnd())
        return nullptr;
    for (const pdf::Link& link : (*text)->links)
        if (position.x >= link.area.x0 && position.x <= link.area.x1 && position.y >= link.area.y0
            && position.y <= link.area.y1)
            return &link;
    return nullptr;
}

QString PageView::selectedText(bool* complete) const
{
    *complete = true;
    if (!m_selection)
        return {};
    const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
    std::u32string s;
    for (int page = from.page; page <= to.page; ++page) {
        const auto text = m_text.value(page);
        if (!text) {
            *complete = false;
            return {};
        }
        const int begin = page == from.page ? from.index : 0;
        const int end = page == to.page ? to.index : int(text->chars.size()) - 1;
        for (int i = begin; i <= end && i < int(text->chars.size()); ++i) {
            s.push_back(text->chars[size_t(i)].code);
            if (text->chars[size_t(i)].lineEnd && !(page == to.page && i == end))
                s.push_back('\n');
        }
    }
    return QString::fromStdU32String(s);
}

void PageView::copySelection()
{
    if (const QByteArray mark = m_marks->copySelected(); !mark.isEmpty() && !m_selection) {
        copyToClipboard([&] {
            auto* data = new QMimeData;
            data->setData(kMarkFormat, mark);
            return data;
        });
        return;
    }
    bool complete = false;
    const QString text = selectedText(&complete);
    m_copyWhenReady = !complete;
    if (!complete)
        m_requestTimer.start(); // 途中のページの文字がまだなら、届いてからコピーする
    else if (!text.isEmpty())
        copyToClipboard(text);
}

std::vector<pdf::TextChar> PageView::selectedChars(int page) const
{
    const auto text = m_text.value(page);
    if (!m_selection || !text)
        return {};
    const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
    if (page < from.page || page > to.page)
        return {};
    const int begin = page == from.page ? from.index : 0;
    const int end = std::min(page == to.page ? to.index + 1 : int(text->chars.size()), int(text->chars.size()));
    return begin < end ? std::vector(text->chars.begin() + begin, text->chars.begin() + end) : std::vector<pdf::TextChar>();
}

// なぞり始めた場所の近くに、文字があるか
bool PageView::textNear(int page, QPointF at) const
{
    constexpr double kReach = 24; // pt
    const auto text = m_text.value(page);
    return text && std::ranges::any_of(text->chars, [&](const pdf::TextChar& c) { return distance(polygon(c.quad).boundingRect(), at) < kReach; });
}

void PageView::pasteMark(int page, QPointF at)
{
    const QMimeData* data = QApplication::clipboard()->mimeData();
    if (data && data->hasFormat(kMarkFormat))
        m_marks->paste(data->data(kMarkFormat), page, at);
    else if (data && data->hasImage())
        if (const QImage image = data->imageData().value<QImage>(); !image.isNull()) {
            QSize pixels;
            const QByteArray file = pictureBytes(image, &pixels);
            m_marks->placePicture(page, at, file, pictureSize(pixels));
        }
}

QSizeF PageView::pictureSize(QSize pixels)
{
    constexpr double kLargest = 240; // 約 85 mm
    const QSizeF natural = QSizeF(pixels) * 0.75; // 96 dpi とみなした大きさ
    return natural.width() > kLargest || natural.height() > kLargest ? natural.scaled(kLargest, kLargest, Qt::KeepAspectRatio) : natural.expandedTo({8, 8});
}

bool PageView::dropPicture(const QString& path, QPoint at)
{
    if (!m_info || !viewport()->rect().contains(at) || !isImageFile(path))
        return false;
    const QPoint p = toPixels(at);
    const int page = positionAt(p).page;
    finishInput();
    m_edit->setMode(EditMode::View);
    QSize pixels;
    const QByteArray file = loadPicture(path, &pixels);
    m_marks->placePicture(page, pointOn(page, p), file, pictureSize(pixels));
    return true;
}

// ---- 書き込みの文字の入力

void PageView::startInput(int page, const stamp::MarkSpec& spec, int id)
{
    finishInput();
    auto* editor = new InputEdit(viewport());
    Input input{editor, page, id, spec, spec.center};
    const bool note = spec.type == pdf::MarkType::Note;
    if (id != 0 && !note) {
        const bool down = spec.style.vertical;
        QTransform turn;
        turn.rotate(spec.angle);
        input.corner += turn.map(QPointF((down ? 1 : -1) * spec.size.width() / 2, -spec.size.height() / 2));
        // 折り返してある文字は、同じ長さで折り返しながら直す
        const QSizeF natural = stamp::drawText(spec.text, spec.style, 0).size;
        const double length = down ? spec.size.height() : spec.size.width();
        if (std::abs(length - (down ? natural.height() : natural.width())) > 0.5)
            input.wrap = length;
    }
    m_input = input;
    editor->setPlaceholderText(note ? tr("コメントを入力") : tr("文字を入力"));
    editor->setPlainText(spec.text);
    editor->selectAll();
    editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->document()->setDocumentMargin(1);
    editor->installEventFilter(this);
    m_format->setParts({.move = !note, .color = !note});
    showInputStyle();
    connect(editor, &QPlainTextEdit::textChanged, this, &PageView::placeInput);
    placeInput();
    editor->show();
    editor->setFocus();
}

void PageView::showInputStyle()
{
    const stamp::MarkStyle& style = m_input->spec.style;
    const bool note = m_input->spec.type == pdf::MarkType::Note;
    m_styling = true;
    m_inputFont->setCurrentFont(QFont(style.font));
    m_format->size()->setValue(style.fontSize);
    m_format->bold()->setChecked(style.bold);
    m_format->color()->setColor(style.color);
    m_format->writing()->setVertical(style.vertical);
    m_styling = false;
    QPalette colors = m_input->editor->palette();
    colors.setColor(QPalette::Base, note ? QColor(0xFFF6D0) : style.fill.isValid() ? style.fill : QColor(Qt::white));
    colors.setColor(QPalette::Text, note ? QColor(Qt::black) : style.color);
    colors.setColor(QPalette::PlaceholderText, Qt::gray);
    m_input->editor->setPalette(colors);
}

void PageView::changeInputStyle(const std::function<void(stamp::MarkStyle&)>& change)
{
    if (m_styling || !m_input)
        return;
    stamp::MarkSpec& spec = m_input->spec;
    const bool down = spec.style.vertical;
    change(spec.style);
    if (down != spec.style.vertical) {
        m_input->wrap = 0;
        if (spec.type == pdf::MarkType::Text) { // 今ある文字の場所から、書き始めの角を移す
            QTransform turn;
            turn.rotate(spec.angle);
            m_input->corner += turn.map(QPointF((down ? -1 : 1) * (spec.style.fontSize * stamp::kLineHeight + 2 * stamp::kTextPadding), 0));
        }
    }
    m_input->styled = true;
    showInputStyle();
    placeInput();
    emit inputStyled(spec);
    if (QApplication::focusWidget() == m_inputFont)
        m_input->editor->setFocus(); // 書体を選んだら、続けて打てるようにする
}

// 入力欄と書式の道具のどちらからも離れたら、入力を終わる。変換の候補・メニュー・ほかのウィンドウでは終わらせない
void PageView::leaveWindow()
{
    finishInput();
    setHandTool(false);
    m_format->hide();
    m_format->setParent(this); // 元のウィンドウと一緒に消えないようにする
}

void PageView::focusMoved(QWidget* now)
{
    if (!m_input || !now || now->window() != window() || now == m_input->editor || m_format->isAncestorOf(now))
        return;
    QMetaObject::invokeMethod(this, [this, editor = QPointer<QWidget>(m_input->editor)] {
        const QWidget* focus = QApplication::focusWidget();
        if (m_input && m_input->editor == editor && focus != editor && !(focus && m_format->isAncestorOf(focus)))
            finishInput();
    }, Qt::QueuedConnection);
}

// 紙の端までの長さ。横書きは右端、縦書きは下端
static double roomFor(const stamp::MarkSpec& spec, QPointF corner, const pdf::PageSize& page)
{
    const bool down = spec.style.vertical;
    switch (int(std::lround(spec.angle)) % 360) {
    case 0: return down ? page.height - corner.y() : page.width - corner.x();
    case 90: return down ? corner.x() : page.height - corner.y();
    case 180: return down ? corner.y() : corner.x();
    case 270: return down ? page.width - corner.x() : corner.y();
    default: return 0;
    }
}

void PageView::placeInput()
{
    if (!m_input)
        return;
    const double ratio = devicePixelRatioF(), k = pixelScale() / ratio; // 1 pt あたりの、画面の論理画素
    InputEdit* editor = m_input->editor;
    const stamp::MarkSpec& spec = m_input->spec;
    const bool note = spec.type == pdf::MarkType::Note, down = spec.style.vertical;
    const double size = note ? std::clamp(spec.style.fontSize * 96 / 72, 12.0, 60.0) : std::max(8.0, spec.style.fontSize * k);
    QFont font(spec.style.font);
    font.setPixelSize(int(std::lround(size)));
    font.setBold(spec.style.bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    editor->setFont(font);
    editor->setVerticalScrollBarPolicy(note && !down ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    const double wrap = m_input->wrap > 0 ? m_input->wrap : roomFor(spec, m_input->corner, m_info->sizes[size_t(m_input->page)]);
    const double frame = editor->frameWidth();
    const QSize view = viewport()->size();
    QSizeF box;
    if (down) {
        const double pad = note ? 6 : stamp::kTextPadding * k;
        const int fits = std::max(1, int(((note ? 220 : wrap * k) - 2 * pad) / size + 1e-6));
        editor->setVertical(InputEdit::Vertical{size, stamp::kLineHeight, pad, note || wrap > 40 ? fits : 0, true});
        box = editor->verticalSize();
        if (note)
            box = box.expandedTo({200, 230});
    } else {
        editor->setVertical({});
        editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        box = {260, 130};
        if (!note) {
            const QFontMetricsF metrics(font);
            double widest = font.pixelSize() * 6;
            const QStringList lines = editor->toPlainText().split(u'\n');
            for (const QString& line : lines)
                widest = std::max(widest, metrics.horizontalAdvance(line));
            const double limit = wrap > 40 ? wrap * k : 1e6;
            const double width = std::max({m_input->wrap * k, 60.0, std::min(widest + font.pixelSize() + 12, std::max(120.0, limit))});
            double rows = 0;
            for (const QString& line : lines)
                rows += std::max(1.0, std::ceil((metrics.horizontalAdvance(line) + 1) / std::max(1.0, width - 12)));
            box = {width, rows * metrics.lineSpacing() + 12};
        }
    }
    QPointF at = viewportPoint(m_input->page, m_input->corner);
    if (down)
        at += QPointF(frame - box.width(), -frame);
    const QPoint place(int(std::clamp(at.x(), 0.0, std::max(0.0, view.width() - box.width()))),
                       int(std::clamp(at.y(), 0.0, std::max(0.0, view.height() - box.height()))));
    editor->setGeometry(QRect(place, box.toSize()));
    m_format->placeNear(viewport(), editor->geometry());
}

void PageView::finishInput()
{
    m_edit->finishInput();
    if (!m_input)
        return;
    QGuiApplication::inputMethod()->commit(); // 変換の途中で終わっても、打った文字をなくさない
    const Input input = *std::exchange(m_input, std::nullopt); // 先に外し、フォーカスの移動で二重に動かないようにする
    const QString text = input.editor->toPlainText();
    input.editor->removeEventFilter(this);
    const QWidget* focus = QApplication::focusWidget();
    if (input.editor->hasFocus() || (focus && m_format->isAncestorOf(focus)))
        setFocus();
    m_format->hide();
    input.editor->hide();
    input.editor->deleteLater();
    stamp::MarkSpec spec = input.spec;
    const bool note = spec.type == pdf::MarkType::Note;
    const QPointF start = [&] { // 入力を始めたときの角
        QTransform turn;
        turn.rotate(spec.angle);
        return note || input.id == 0 ? spec.center : spec.center + turn.map(QPointF((spec.style.vertical ? 1 : -1) * spec.size.width() / 2, -spec.size.height() / 2));
    }();
    if (input.id != 0 && text == spec.text && !input.styled && QLineF(start, input.corner).length() < 0.01)
        return;
    if (text.trimmed().isEmpty() && (input.id == 0 || !note)) {
        if (input.id != 0)
            m_marks->remove(input.page, input.id); // 文字をすべて消した
        return;
    }
    spec.text = text;
    if (!note) {
        // 入力したときに折り返したところで、書き込みも折り返す
        const bool down = spec.style.vertical;
        spec.size = {};
        spec.size = spec.drawing().size;
        const double length = input.wrap > 0 ? input.wrap : roomFor(spec, input.corner, m_info->sizes[size_t(input.page)]);
        if (length > 40 && (input.wrap > 0 || (down ? spec.size.height() : spec.size.width()) > length))
            spec.resize({length, length});
        QTransform turn;
        turn.rotate(spec.angle);
        spec.center = input.corner + turn.map(QPointF((down ? -1 : 1) * spec.size.width() / 2, spec.size.height() / 2));
    }
    if (input.id != 0)
        m_marks->replace(input.page, input.id, spec);
    else
        m_marks->add(input.page, spec, true);
}

// ---- つかんで動かす

void PageView::setHandTool(bool on)
{
    if (on == m_handTool)
        return;
    if (on)
        finishInput();
    m_handTool = on;
    refreshCursor();
    emit handToolChanged(on);
}

void PageView::setHandHeld(bool held)
{
    if (held == m_handHeld)
        return;
    m_handHeld = held;
    refreshCursor();
}

void PageView::refreshCursor()
{
    if (m_panning)
        return; // ドラッグの途中でスペースキーを離しても、マウスを離すまで続ける
    if (handActive()) {
        m_marks->leave();
        viewport()->setCursor(Qt::OpenHandCursor);
        viewport()->setToolTip({});
        return;
    }
    viewport()->setCursor(Qt::ArrowCursor);
    if (m_info && viewport()->underMouse()) { // 元の道具のカーソルに戻す
        const QPointF at = QPointF(m_lastMouse) / devicePixelRatioF();
        QMouseEvent move(QEvent::MouseMove, at, viewport()->mapToGlobal(at), Qt::NoButton, QGuiApplication::mouseButtons(), Qt::NoModifier);
        mouseMoveEvent(&move);
    }
}

bool PageView::handKey(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();
    if (m_handHeld && ((type == QEvent::WindowDeactivate && watched == window()) || (type == QEvent::Hide && watched == this))) {
        setHandHeld(false); // キーを離したことが届かないため
        return false;
    }
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease)
        return false;
    const auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() != Qt::Key_Space || !watched->isWidgetType())
        return false;
    if (type == QEvent::KeyRelease) {
        if (!m_handHeld)
            return false;
        if (!key->isAutoRepeat())
            setHandHeld(false);
        return true;
    }
    if (m_handHeld)
        return true;
    auto* target = static_cast<QWidget*>(watched);
    if (!m_info || !isVisible() || target->window() != window() || QApplication::activePopupWidget() || key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    // 文字を入れる場所では、ふつうの空白にする
    if (qobject_cast<QLineEdit*>(target) || qobject_cast<QPlainTextEdit*>(target) || qobject_cast<QTextEdit*>(target) || qobject_cast<QAbstractSpinBox*>(target))
        return false;
    if (const auto* combo = qobject_cast<QComboBox*>(target); combo && combo->isEditable())
        return false;
    if (target != this && target != viewport() && !viewport()->underMouse())
        return false; // 紙面の外では、ボタンを押すなどの元の働きを残す
    if (!key->isAutoRepeat())
        setHandHeld(true);
    return true;
}

bool PageView::eventFilter(QObject* watched, QEvent* event)
{
    if (handKey(watched, event))
        return true;
    if (m_input && watched == m_input->editor) {
        if (event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape || (key->key() == Qt::Key_Return && key->modifiers() & Qt::ControlModifier)) {
                finishInput();
                return true;
            }
        }
    }
    return QAbstractScrollArea::eventFilter(watched, event);
}

void PageView::leaveEvent(QEvent*) { m_marks->leave(); }

void PageView::clearSelection()
{
    m_selection.reset();
    viewport()->update();
    emit selectionChanged();
}

std::map<int, std::vector<fz_rect>> PageView::selectionAreas() const
{
    std::map<int, std::vector<fz_rect>> result;
    if (!m_selection)
        return result;
    const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
    for (int page = from.page; page <= to.page; ++page) {
        bool fresh = true;
        for (const pdf::TextChar& c : selectedChars(page)) {
            const fz_rect r = fz_rect_from_quad(c.quad);
            if (fresh)
                result[page].push_back(r);
            else
                result[page].back() = fz_union_rect(result[page].back(), r);
            fresh = c.lineEnd;
        }
    }
    return result;
}

void PageView::selectPageText()
{
    const auto text = m_text.value(m_page);
    if (!text || text->chars.empty())
        return;
    m_selection = Selection{{m_page, 0}, {m_page, int(text->chars.size()) - 1}};
    viewport()->update();
    emit selectionChanged();
}

// ---- 操作

void PageView::resizeEvent(QResizeEvent*)
{
    if (!m_info)
        return;
    const QPoint top{viewportPixels().width() / 2, 0};
    const Position keep = positionAt(top);
    relayout();
    if (m_fit != Fit::None) {
        setFit(m_fit);
    } else {
        scrollTo(keep, top);
        viewChanged();
    }
}

void PageView::scrollContentsBy(int, int)
{
    placeInput();
    m_edit->placeInput();
    viewChanged();
}

bool PageView::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::NativeGesture) {
        auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture && m_info) {
            m_fit = Fit::None;
            applyScale(m_zoom * (1 + gesture->value()), toPixels(gesture->position()));
            return true;
        }
    }
    if (event->type() == QEvent::DevicePixelRatioChange && m_info)
        relayout();
    return QAbstractScrollArea::viewportEvent(event);
}

void PageView::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier || handActive()) {
        if (m_info) {
            m_fit = Fit::None;
            applyScale(m_zoom * std::pow(1.2, event->angleDelta().y() / 120.0), toPixels(event->position()));
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void PageView::keyPressEvent(QKeyEvent* event)
{
    if (m_edit->keyPress(event))
        return;
    if (m_marks->isDrawingPath() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        m_marks->finishPath();
        return;
    }
    QScrollBar* bar = verticalScrollBar();
    const int step = viewportPixels().height() * 9 / 10;
    if (event->matches(QKeySequence::Paste)) {
        const QPoint middle(viewportPixels().width() / 2, viewportPixels().height() / 2);
        const QPoint at = QRect({}, viewportPixels()).contains(m_lastMouse) ? m_lastMouse : middle;
        const int page = positionAt(at).page;
        pasteMark(page, pointOn(page, at));
        return;
    }
    if (m_marks->selected()) {
        const double step = event->modifiers() & Qt::ShiftModifier ? 10 : 1;
        switch (event->key()) {
        case Qt::Key_Delete:
        case Qt::Key_Backspace: m_marks->deleteSelected(); return;
        case Qt::Key_Left: m_marks->nudge(-step, 0); return;
        case Qt::Key_Right: m_marks->nudge(step, 0); return;
        case Qt::Key_Up: m_marks->nudge(0, -step); return;
        case Qt::Key_Down: m_marks->nudge(0, step); return;
        default: break;
        }
    }
    switch (event->key()) {
    case Qt::Key_PageDown: bar->setValue(bar->value() + step); return;
    case Qt::Key_PageUp: bar->setValue(bar->value() - step); return;
    case Qt::Key_Home: goToPage(0); return;
    case Qt::Key_End: goToPage(pageCount() - 1); return;
    case Qt::Key_Escape:
        if (m_marks->cancel())
            return;
        if (m_selection) {
            m_selection.reset();
            viewport()->update();
            emit selectionChanged();
            return;
        }
        break;
    default: break;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void PageView::mousePressEvent(QMouseEvent* event)
{
    if (m_panning)
        return;
    m_pressed = m_lastMouse = toPixels(event->position());
    if (!m_info)
        return;
    if (event->button() == Qt::MiddleButton || (event->button() == Qt::LeftButton && handActive())) {
        m_panning = true;
        m_panButton = event->button();
        viewport()->setCursor(Qt::ClosedHandCursor);
    } else if (event->button() == Qt::LeftButton) {
        finishInput();
        const Position at = positionAt(m_pressed);
        m_dragPage = at.page;
        const bool marksFirst = m_edit->mode() == EditMode::View && !m_edit->askingArea()
                             && (m_marks->tool() != Tool::Select || m_marks->markAt(at.page, {at.x, at.y}, 3 / pixelScale()));
        if (!marksFirst && m_edit->press(at.page, {at.x, at.y}, pixelScale())) {
            m_marks->clearSelection();
            m_selection.reset();
            viewport()->update();
            emit selectionChanged();
            return;
        }
        if (m_marks->press(at.page, {at.x, at.y}, pixelScale(), m_options.rotation)) {
            if (m_selection) {
                m_selection.reset();
                emit selectionChanged();
            }
            viewport()->update();
            return;
        }
        if (m_marks->marksText() && m_text.contains(at.page) && !textNear(at.page, {at.x, at.y})) {
            m_selection.reset();
            m_marks->startBand(at.page, {at.x, at.y});
            return;
        }
        const auto caret = caretAt(m_pressed, true);
        if (event->modifiers() & Qt::ShiftModifier && m_selection && caret) {
            m_selection->head = *caret;
        } else {
            m_selection.reset();
            m_selecting = caret.has_value();
        }
        viewport()->update();
        emit selectionChanged();
    }
}

void PageView::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint p = toPixels(event->position());
    if (m_panning) {
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - (p.x() - m_lastMouse.x()));
        verticalScrollBar()->setValue(verticalScrollBar()->value() - (p.y() - m_lastMouse.y()));
        m_lastMouse = p;
        return;
    }
    m_lastMouse = p;
    if (!m_info)
        return;
    if (handActive() && event->buttons() == Qt::NoButton) {
        viewport()->setCursor(Qt::OpenHandCursor);
        return;
    }
    if (m_edit->isDragging()) {
        m_edit->drag(pointOn(m_dragPage, p), event->modifiers());
        return;
    }
    if (m_marks->isDragging()) {
        m_marks->drag(pointOn(m_dragPage, p), event->modifiers());
        return;
    }
    if (m_selecting && (event->buttons() & Qt::LeftButton)) {
        if (!m_selection && (p - m_pressed).manhattanLength() < QApplication::startDragDistance() * devicePixelRatioF())
            return;
        if (const auto caret = caretAt(p, true)) {
            if (!m_selection)
                if (const auto start = caretAt(m_pressed, true))
                    m_selection = Selection{*start, *start};
            if (m_selection)
                m_selection->head = *caret;
            viewport()->update();
        }
        const bool outside = !QRect({}, viewportPixels()).contains(p);
        if (outside != m_autoScroll.isActive())
            outside ? m_autoScroll.start() : m_autoScroll.stop();
        return;
    }
    const Position at = positionAt(p);
    m_marks->hover(at.page, {at.x, at.y}, m_options.rotation);
    m_edit->hover(at.page, {at.x, at.y});
    const bool onMark = m_edit->mode() == EditMode::View && !m_edit->askingArea() && (m_marks->tool() != Tool::Select || m_marks->markAt(at.page, {at.x, at.y}, 3 / pixelScale()));
    if (const auto cursor = onMark ? std::nullopt : m_edit->cursorAt(at.page, {at.x, at.y}, pixelScale())) {
        viewport()->setCursor(*cursor);
        viewport()->setToolTip(m_edit->toolTipAt(at.page, {at.x, at.y}));
        return;
    }
    if (const auto cursor = m_marks->cursorAt(at.page, {at.x, at.y}, pixelScale())) {
        viewport()->setCursor(*cursor);
        const pdf::MarkInfo* mark = m_marks->tool() == Tool::Select ? m_marks->markAt(at.page, {at.x, at.y}, 3 / pixelScale()) : nullptr;
        const bool show = mark && mark->type != pdf::MarkType::Text && mark->type != pdf::MarkType::Stamp;
        viewport()->setToolTip(show ? QString::fromStdString(mark->contents).toHtmlEscaped() : QString());
        return;
    }
    const pdf::Link* link = linkAt(p);
    viewport()->setCursor(link ? Qt::PointingHandCursor : caretAt(p, false) ? Qt::IBeamCursor : Qt::ArrowCursor);
    viewport()->setToolTip(link ? (link->page >= 0 ? tr("%1 ページへ移動").arg(link->page + 1) : QString::fromStdString(link->uri))
                                : QString());
}

void PageView::mouseReleaseEvent(QMouseEvent* event)
{
    m_autoScroll.stop();
    if (m_panning) {
        if (event->button() == m_panButton) {
            m_panning = false;
            refreshCursor();
        }
        return;
    }
    if (event->button() != Qt::LeftButton || !m_info)
        return;
    if (m_edit->isDragging()) {
        m_edit->release();
        return;
    }
    if (m_marks->isDragging()) {
        const pdf::PageSize s = m_info->sizes[size_t(m_dragPage)];
        m_marks->release({s.width, s.height});
        return;
    }
    m_selecting = false;
    if (m_selection) {
        if (m_marks->marksText()) {
            const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
            for (int page = from.page; page <= to.page; ++page)
                m_marks->markText(page, selectedChars(page));
            m_selection.reset();
        }
        emit selectionChanged();
        return;
    }
    if ((toPixels(event->position()) - m_pressed).manhattanLength() > 6)
        return;
    if (m_marks->tool() == Tool::Select)
        if (const Position at = positionAt(m_pressed); const pdf::MarkInfo* mark = m_marks->markAt(at.page, {at.x, at.y}, 3 / pixelScale())) {
            m_marks->select(at.page, *mark);
            return;
        }
    if (const pdf::Link* link = linkAt(m_pressed)) {
        if (link->page >= 0)
            goToPage(link->page, link->y);
        else
            emit linkActivated(QString::fromStdString(link->uri));
    }
}

// ダブルクリックで、その行を選ぶ
void PageView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (!m_info || event->button() != Qt::LeftButton)
        return;
    if (handActive()) { // 続けて 2 回つかんだとき
        mousePressEvent(event);
        return;
    }
    if (m_marks->isDrawingPath()) {
        m_marks->finishPath();
        return;
    }
    if (m_marks->tool() != Tool::Select)
        return;
    if (const Position at = positionAt(toPixels(event->position())); m_edit->doubleClick(at.page, {at.x, at.y}))
        return;
    if (const auto& selected = m_marks->selected()) {
        // 書き込みの文字とふせんは、ダブルクリックで直す
        const bool editable = selected->spec && (selected->spec->type == pdf::MarkType::Text || selected->spec->type == pdf::MarkType::Note);
        if (editable && !selected->info.locked) {
            m_marks->isDragging() ? m_marks->release({1e6, 1e6}) : void();
            startInput(selected->page, *selected->spec, selected->info.id);
        }
        return;
    }
    const auto caret = caretAt(toPixels(event->position()), false);
    if (!caret)
        return;
    const auto& chars = m_text.value(caret->page)->chars;
    int first = caret->index, last = caret->index;
    while (first > 0 && !chars[size_t(first - 1)].lineEnd)
        --first;
    while (last + 1 < int(chars.size()) && !chars[size_t(last)].lineEnd)
        ++last;
    m_selection = Selection{{caret->page, first}, {caret->page, last}};
    m_selecting = false;
    viewport()->update();
    emit selectionChanged();
}

void PageView::contextMenuEvent(QContextMenuEvent* event)
{
    if (!m_info)
        return;
    const QPoint p = toPixels(event->pos());
    const Position at = positionAt(p);
    QMenu menu(this);
    if (m_edit->fillMenu(menu, at.page, {at.x, at.y})) {
        if (!menu.isEmpty())
            menu.exec(event->globalPos());
        return;
    }
    const pdf::MarkInfo* mark = m_marks->markAt(at.page, {at.x, at.y}, 3 / pixelScale());
    if (mark && !m_selection) {
        m_marks->select(at.page, *mark);
        const MarkLayer::Selected selected = *m_marks->selected();
        const bool own = selected.spec.has_value();
        const bool text = own && (selected.spec->type == pdf::MarkType::Text || selected.spec->type == pdf::MarkType::Note);
        if (text)
            menu.addAction(tr("文字を直す"), this, [=, this] { startInput(selected.page, *selected.spec, selected.info.id); });
        menu.addAction(tr("コピー"), this, &PageView::copySelection)->setEnabled(own);
        menu.addAction(tr("返信を書く…"), this, [=, this] { emit replyRequested(selected.page, selected.info); });
        if (own && selected.spec->canRotate()) {
            menu.addAction(tr("右に 90° 回す"), this, [this] { m_marks->rotateSelected(90); });
            menu.addAction(tr("左に 90° 回す"), this, [this] { m_marks->rotateSelected(-90); });
        }
        if (own && selected.spec->quads.empty())
            menu.addAction(tr("ほかのページの同じ場所にも置く…"), this, &PageView::repeatRequested);
        menu.addSeparator();
        menu.addAction(tr("削除"), this, [this] { m_marks->deleteSelected(); })->setEnabled(!selected.info.locked);
    } else {
        menu.addAction(tr("コピー"), this, &PageView::copySelection)->setEnabled(hasSelection());
        const QMimeData* data = QApplication::clipboard()->mimeData();
        if (data && (data->hasFormat(kMarkFormat) || data->hasImage()))
            menu.addAction(data->hasFormat(kMarkFormat) ? tr("注釈を貼り付け") : tr("コピーした画像を貼る"), this, [=, this] { pasteMark(at.page, {at.x, at.y}); });
        menu.addAction(tr("このページの文字をすべて選択"), this, &PageView::selectPageText);
        if (m_selection) {
            menu.addSeparator();
            const std::pair<QString, Tool> tools[] = {{tr("蛍光ペン"), Tool::Highlight}, {tr("下線"), Tool::Underline}, {tr("取り消し線"), Tool::StrikeOut}};
            for (const auto& [label, tool] : tools)
                menu.addAction(label, this, [this, tool = tool] { markSelection(tool); });
        }
    }
    menu.exec(event->globalPos());
}

void PageView::markSelection(Tool tool)
{
    m_marks->setTool(tool);
    if (!m_selection)
        return; // これから文字をなぞる
    const auto [from, to] = std::minmax(m_selection->anchor, m_selection->head);
    for (int page = from.page; page <= to.page; ++page)
        m_marks->markText(page, selectedChars(page));
    m_selection.reset();
    m_marks->setTool(Tool::Select);
    emit selectionChanged();
}

} // namespace pagiseal::app
