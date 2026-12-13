#pragma once

#include <QTimer>
#include <QWidget>

#include <vector>

class QAction;
class QMenu;
class QToolButton;

namespace pagiseal::app {

// 絵と名前の付いた大きなボタンを横に並べる。
// 入りきらないボタンは隠したままにせず、［ほかの道具］のメニューにまとめる
class ToolStrip : public QWidget {
    Q_OBJECT
public:
    explicit ToolStrip(QWidget* parent = nullptr);

    // ボタンには action の iconText を出す。絵がなければ 2 行の文字にできる
    QToolButton* addTool(QAction* action);
    QToolButton* addMenuTool(QAction* action, QMenu* menu);
    void addField(QWidget* widget); // 入力欄など。いつも出す
    void addGap();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    int overflowCount() const { return m_overflow; } // メニューに移ったボタンの数

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    struct Item {
        QWidget* widget = nullptr; // なければ、すき間
        QAction* action = nullptr; // なければ、いつも出す
    };
    void arrange();
    int buttonHeight() const;

    std::vector<Item> m_items;
    QToolButton* m_more;
    QMenu* m_moreMenu;
    QTimer m_timer;
    int m_overflow = 0;
};

} // namespace pagiseal::app
