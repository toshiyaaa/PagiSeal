#include "app/SlideShow.h"

#include "app/DocumentWorker.h"

#include <QActionGroup>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCursor>
#include <QMenu>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

SlideShow::SlideShow(DocumentWorker* worker, int pageCount, int firstPage, int rotation, QWidget* parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint), m_worker(worker), m_count(pageCount), m_rotation(rotation), m_page(firstPage)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setWindowTitle(tr("スライドショー"));
    setFocusPolicy(Qt::StrongFocus);
    setCursor(laserPointer(devicePixelRatioF()));
    connect(worker, &DocumentWorker::slideReady, this, [this](int page, QSize wanted, const QImage& image) {
        m_asked.remove(page);
        if (wanted == pixels() && std::abs(page - m_page) <= 1) {
            m_images[page] = image;
            update();
        }
        request();
    });
    connect(&m_auto, &QTimer::timeout, this, &SlideShow::next);
    m_hint.setSingleShot(true);
    connect(&m_hint, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    m_hint.start(5000);
}

// 赤く光る点。OS のカーソルとして出すので、遅れずに動く
QCursor SlideShow::laserPointer(double ratio)
{
    constexpr int kSide = 40;
    QPixmap picture(QSize(kSide, kSide) * ratio);
    picture.setDevicePixelRatio(ratio);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const QPointF middle(kSide / 2.0, kSide / 2.0);
    QRadialGradient glow(middle, kSide / 2.0);
    glow.setColorAt(0, QColor(255, 20, 20, 230));
    glow.setColorAt(0.35, QColor(255, 20, 20, 130));
    glow.setColorAt(1, QColor(255, 0, 0, 0));
    painter.setBrush(glow);
    painter.drawEllipse(middle, kSide / 2.0, kSide / 2.0);
    QRadialGradient core(middle, 6.5);
    core.setColorAt(0, QColor(255, 235, 225));
    core.setColorAt(0.4, QColor(255, 70, 60));
    core.setColorAt(1, QColor(235, 0, 0));
    painter.setBrush(core);
    painter.drawEllipse(middle, 6.5, 6.5);
    painter.end();
    return QCursor(picture, kSide / 2, kSide / 2);
}

void SlideShow::setInterval(int seconds)
{
    seconds > 0 ? m_auto.start(seconds * 1000) : m_auto.stop();
}

// 見ているページと、次・前のページを先に描いておく
void SlideShow::request()
{
    if (!m_worker || m_closed || size().isEmpty())
        return;
    for (auto it = m_images.begin(); it != m_images.end();)
        it = std::abs(it.key() - m_page) > 1 ? m_images.erase(it) : std::next(it);
    for (const int page : {m_page, m_page + 1, m_page - 1})
        if (page >= 0 && page < m_count && !m_images.contains(page) && m_asked.isEmpty()) {
            m_asked.insert(page);
            m_worker->renderSlide(page, pixels(), m_rotation);
        }
}

void SlideShow::go(int page)
{
    m_blank = false;
    m_page = std::clamp(page, 0, m_count);
    if (m_auto.isActive())
        m_auto.start(); // 手でめくったら、そこから数え直す
    if (m_page >= m_count)
        m_auto.stop();
    request();
    update();
}

void SlideShow::next()
{
    if (m_blank)
        go(m_page);
    else if (m_page >= m_count)
        close();
    else
        go(m_page + 1);
}

void SlideShow::previous() { go(m_blank ? m_page : m_page - 1); }

void SlideShow::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (m_blank)
        return;
    QFont font = this->font();
    font.setPointSizeF(font.pointSizeF() * 1.3);
    painter.setFont(font);
    if (m_page >= m_count) {
        painter.setPen(QColor(0xC4C6D0));
        painter.drawText(rect(), Qt::AlignCenter, tr("終わりです。クリックすると元の画面に戻ります"));
        return;
    }
    if (const auto it = m_images.constFind(m_page); it != m_images.constEnd()) {
        const QSizeF shown = QSizeF(it->size()) / devicePixelRatioF();
        painter.drawImage(QRectF(QPointF((width() - shown.width()) / 2, (height() - shown.height()) / 2), shown), *it);
    }
    if (m_hint.isActive()) {
        const QString text = tr("クリック：次へ　　右クリック：メニュー　　Esc：終わる");
        QRect box = painter.fontMetrics().boundingRect(text).adjusted(-22, -12, 22, 12);
        box.moveCenter({width() / 2, height() - 50});
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 190));
        painter.drawRoundedRect(box, 6, 6);
        painter.setPen(Qt::white);
        painter.drawText(box, Qt::AlignCenter, text);
    }
}

void SlideShow::resizeEvent(QResizeEvent*)
{
    m_images.clear();
    m_asked.clear();
    request();
}

void SlideShow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton || event->button() == Qt::ForwardButton)
        next();
    else if (event->button() == Qt::BackButton)
        previous();
}

void SlideShow::wheelEvent(QWheelEvent* event)
{
    m_wheel += event->angleDelta().y();
    if (std::abs(m_wheel) < 120)
        return;
    const bool back = m_wheel > 0;
    m_wheel = 0;
    if (back)
        previous();
    else if (m_page < m_count) // 回しすぎて終わってしまわないようにする
        next();
}

void SlideShow::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Escape:
    case Qt::Key_F5:
    case Qt::Key_F11: close(); break;
    case Qt::Key_Right:
    case Qt::Key_Down:
    case Qt::Key_PageDown:
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter: next(); break;
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_PageUp:
    case Qt::Key_Backspace: previous(); break;
    case Qt::Key_Home: go(0); break;
    case Qt::Key_End: go(m_count - 1); break;
    case Qt::Key_B:
    case Qt::Key_Period:
        m_blank = !m_blank;
        update();
        break;
    default: QWidget::keyPressEvent(event);
    }
}

void SlideShow::contextMenuEvent(QContextMenuEvent* event)
{
    const int rest = m_auto.isActive() ? m_auto.interval() : 0;
    m_auto.stop(); // メニューを見ている間は、めくらない
    int chosen = rest / 1000;
    QMenu menu(this);
    menu.setCursor(Qt::ArrowCursor);
    menu.addAction(tr("次のページ"), this, &SlideShow::next);
    menu.addAction(tr("前のページ"), this, &SlideShow::previous)->setEnabled(m_page > 0);
    menu.addAction(tr("最初のページ"), this, [this] { go(0); });
    menu.addSeparator();
    QMenu* pace = menu.addMenu(tr("自動でめくる"));
    pace->setCursor(Qt::ArrowCursor);
    for (const int seconds : {0, 3, 5, 10, 20, 30, 60}) {
        QAction* a = pace->addAction(seconds == 0 ? tr("しない") : tr("%1 秒ごと").arg(seconds), this, [&chosen, seconds] { chosen = seconds; });
        a->setCheckable(true);
        a->setChecked(seconds == chosen);
    }
    menu.addAction(m_blank ? tr("画面を戻す") : tr("画面を黒くして休む"), this, [this] {
        m_blank = !m_blank;
        update();
    });
    menu.addSeparator();
    const QAction* end = menu.addAction(tr("スライドショーを終わる"));
    const QPointer<SlideShow> self = this;
    const QAction* picked = menu.exec(event->globalPos());
    if (!self)
        return;
    if (picked && picked == end)
        close();
    else
        setInterval(chosen);
}

void SlideShow::closeEvent(QCloseEvent* event)
{
    if (!std::exchange(m_closed, true))
        emit finished(std::min(m_page, m_count - 1));
    event->accept();
}

} // namespace pagiseal::app
