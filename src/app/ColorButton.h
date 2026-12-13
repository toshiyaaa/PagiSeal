#pragma once

#include <QColor>
#include <QToolButton>

namespace pagiseal::app {

// 今の色を見せ、押すとよく使う色の一覧を出すボタン
class ColorButton : public QToolButton {
    Q_OBJECT
public:
    explicit ColorButton(const QString& name, bool allowNone = false, QWidget* parent = nullptr);
    QColor color() const { return m_color; } // 「なし」なら無効な色
    void setColor(const QColor& color);

signals:
    void colorChosen(const QColor& color);

protected:
    void changeEvent(QEvent* event) override;

private:
    void choose(const QColor& color);
    QIcon swatch(const QColor& color) const;
    QColor m_color;
};

} // namespace pagiseal::app
