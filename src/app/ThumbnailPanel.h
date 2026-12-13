#pragma once

#include <QCache>
#include <QImage>
#include <QListView>

#include <vector>

namespace pagiseal::app {

// ページの小さな一覧。見えている分だけを頼む。
// 複数を選んで、ドラッグで並べ替えられる。ファイルを落とすと、その位置に入れる
class ThumbnailPanel : public QListView {
    Q_OBJECT
public:
    explicit ThumbnailPanel(QWidget* parent = nullptr);
    void setPageCount(int count);
    // ページの並びが変わった。同じページの画像は使い続ける
    void setPages(const std::vector<int>& before, const std::vector<int>& now);
    void setCurrentPage(int page);
    void setThumbnail(int page, const QImage& image);
    void markStale(); // 内容が変わったので、見えているものから描き直す
    std::vector<int> missing() const;
    std::vector<int> selectedPages() const; // 番号の小さい順
    void selectPages(const std::vector<int>& pages);

signals:
    void pageChosen(int page);
    void missingChanged();
    void pagesMoved(const std::vector<int>& pages, int before); // before の前に移す
    void filesDropped(const QStringList& files, int before);
    void menuRequested(const QPoint& globalPosition);
    void deleteRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void startDrag(Qt::DropActions actions) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    class Model;
    int placeAt(const QPoint& position) const;
    Model* m_model;
    int m_dropAt = -1;
};

} // namespace pagiseal::app
