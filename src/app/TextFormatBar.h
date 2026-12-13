// 紙面に文字を入力している間、入力欄のそばに出す書式の道具
#pragma once

#include <QFrame>

class QComboBox;
class QDoubleSpinBox;
class QToolButton;

namespace pagiseal::app {

class ColorButton;

// 横書きと縦書きの切り替え
class WritingSwitch : public QWidget {
    Q_OBJECT
public:
    explicit WritingSwitch(QWidget* parent = nullptr);
    bool isVertical() const;
    void setVertical(bool on); // changed は出さない
    void refreshIcons();

signals:
    void changed(bool vertical); // 利用者が切り替えた

private:
    QToolButton *m_across, *m_down;
};

class TextFormatBar : public QFrame {
    Q_OBJECT
public:
    // font は書体を選ぶ欄。持ち主は、この部品になる
    explicit TextFormatBar(QComboBox* font, QWidget* parent = nullptr);

    QComboBox* font() const { return m_font; }
    QDoubleSpinBox* size() const { return m_size; }
    ColorButton* color() const { return m_color; }
    QToolButton* bold() const { return m_bold; }
    WritingSwitch* writing() const { return m_writing; }
    struct Parts {
        bool move = true, font = true, bold = true, color = true;
    };
    void setParts(const Parts& parts); // 大きさと縦書きは、いつも出す
    // view の中の box のそばに出す。紙面の文字を隠さないよう、上か下の空いている側に置く
    void placeNear(const QWidget* view, const QRect& box);
    void refreshIcons();

signals:
    void moved(QPoint delta); // 入力している文字を動かす（画面の論理画素）
    void finished();          // ［決定］を押した

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QToolButton* m_move;
    QComboBox* m_font;
    QDoubleSpinBox* m_size;
    QToolButton* m_bold;
    ColorButton* m_color;
    WritingSwitch* m_writing;
    QToolButton* m_done;
    QPoint m_grabbed;
};

} // namespace pagiseal::app
