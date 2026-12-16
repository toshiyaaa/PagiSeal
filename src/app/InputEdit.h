// 紙面の上に出す文字の入力欄。縦書きにもできる
#pragma once

#include "core/stamp/MarkSpec.h"

#include <QPlainTextEdit>
#include <QTimer>

namespace pagiseal::app {

// 文字の内容・元に戻す・貼り付け・日本語入力は QPlainTextEdit の働きをそのまま使い、
// 縦書きのときだけ、描き方・カーソルの動き・押した場所の求め方を変える
class InputEdit : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit InputEdit(QWidget* parent);

    struct Vertical {
        double size = 16;      // 文字の大きさ（画素）
        double pitch = 1.4;    // 列の間隔（文字の大きさの何倍か）
        double margin = 2;     // まわりの余白（画素）
        int perColumn = 0;     // 折り返す文字数。0 なら折り返さない
        bool pairDigits = true;
    };
    void setVertical(const std::optional<Vertical>& vertical);
    bool isVertical() const { return m_vertical.has_value(); }
    void placeCaret(const QPoint& at); // viewport の中の場所にカーソルを置く
    QSizeF verticalSize() const; // すべての文字が入る、欄の大きさ（枠の線を含む）
    QString shownText() const;   // 変換中の文字を含む
    bool hasPasted() const { return m_pasted; } // ほかからコピーした文字を貼り付けた

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

signals:
    void composed(); // 変換中の文字が変わった

protected:
    void insertFromMimeData(const QMimeData* source) override;
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;

private:
    stamp::VerticalLayout arrange() const;
    QRectF cellRect(int column, int row) const;
    std::pair<int, int> caretCell(const stamp::VerticalLayout& layout, int index) const;
    int indexAt(const stamp::VerticalLayout& layout, double column, double row) const;
    int indexAt(QPointF at) const;
    void moveTo(int index, bool select);
    void refresh();

    std::optional<Vertical> m_vertical;
    QString m_composing;       // 変換中の文字
    int m_composingCursor = 0; // その中のカーソル
    bool m_pasted = false;
    bool m_caretShown = true;
    QTimer m_blink;
};

} // namespace pagiseal::app
