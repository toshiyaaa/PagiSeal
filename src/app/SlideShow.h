// スライドショー。1 ページずつ、画面いっぱいに見せる
#pragma once

#include "platform/KeepAwake.h"

#include <QHash>
#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QWidget>

namespace pagiseal::app {

class DocumentWorker;

class SlideShow : public QWidget {
    Q_OBJECT
public:
    SlideShow(DocumentWorker* worker, int pageCount, int firstPage, int rotation, QWidget* parent);

    int page() const { return m_page; } // 最後まで見終わったあとは pageCount と同じ
    bool isReady() const { return m_page >= m_count || m_blank || m_images.contains(m_page); }
    // 何秒ごとに自動でめくるか。0 なら自動ではめくらない
    void setInterval(int seconds);
    static QCursor laserPointer(double ratio);

public slots:
    void next();
    void previous();

signals:
    void finished(int lastPage);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override { mousePressEvent(event); }
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void go(int page);
    void request();
    QSize pixels() const { return size() * devicePixelRatioF(); }

    QPointer<DocumentWorker> m_worker;
    const int m_count;
    const int m_rotation;
    int m_page;
    bool m_blank = false;  // 画面を黒くして休んでいる
    bool m_closed = false;
    int m_wheel = 0;
    QHash<int, QImage> m_images; // 今のページと前後
    QSet<int> m_asked;
    QTimer m_auto;
    QTimer m_hint; // 動いている間、操作の説明を出す
    KeepAwake m_awake;
};

} // namespace pagiseal::app
