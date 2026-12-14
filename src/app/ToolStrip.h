#pragma once

#include <QTimer>
#include <QWidget>

#include <functional>
#include <vector>

class QAction;
class QMenu;
class QToolButton;

namespace pagiseal::app {

// 絵と名前の付いた大きなボタンを横に並べる。
// 入りきらないボタンは隠したままにせず、［ほかの道具］のメニューにまとめる。
// 道具は action の objectName で見分け、利用者が並べ替えられる
class ToolStrip : public QWidget {
    Q_OBJECT
public:
    static constexpr const char* kGapId = "|";

    explicit ToolStrip(QWidget* parent = nullptr);

    // ボタンには action の iconText を出す。絵がなければ 2 行の文字にできる
    QToolButton* addTool(QAction* action);
    void addField(QWidget* widget, const QString& id); // 入力欄など。メニューには移さない。同じ id のものは一緒に動く
    void addGap();

    QStringList defaults() const { return m_defaults; } // はじめの並び
    // 並べ直す。まだこの列にない道具は、find で探してボタンを作る
    void setPlan(const QStringList& ids, const std::function<QAction*(const QString&)>& find);
    const std::vector<QAction*>& ownTools() const { return m_own; } // はじめから、この列にある道具
    void refreshSize(); // ボタンの絵の大きさが変わったとき

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    int overflowCount() const { return m_overflow; } // メニューに移ったボタンの数

signals:
    void menuRequested(const QString& id, const QPoint& position); // 右クリック。ボタンの上でなければ id は空

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct Item {
        QWidget* widget = nullptr; // なければ、すき間
        QAction* action = nullptr; // なければ、いつも出す
        QString id;
    };
    Item makeButton(QAction* action);
    void arrange();
    int buttonHeight() const;

    std::vector<Item> m_pool;  // 作ってあるもの。並びから外しても残す
    std::vector<Item> m_items; // 今の並び
    std::vector<QAction*> m_own;
    QStringList m_defaults;
    QToolButton* m_more;
    QMenu* m_moreMenu;
    QTimer m_timer;
    int m_overflow = 0;
};

} // namespace pagiseal::app
