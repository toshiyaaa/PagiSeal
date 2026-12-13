#include "app/ColorButton.h"

#include "app/Theme.h"

#include <QColorDialog>
#include <QEvent>
#include <QMenu>
#include <QPainter>

namespace pagiseal::app {

ColorButton::ColorButton(const QString& name, bool allowNone, QWidget* parent) : QToolButton(parent)
{
    setToolTip(name);
    setAccessibleName(name);
    setPopupMode(InstantPopup);
    setIconSize({26, 26});
    auto* menu = new QMenu(this);
    const std::pair<QString, QColor> colors[] = {
        {tr("朱色"), QColor(0xD2301F)}, {tr("赤"), QColor(0xE00000)},   {tr("青"), QColor(0x1F5FD0)},
        {tr("藍色"), QColor(0x24376A)}, {tr("緑"), QColor(0x1E8E4A)},   {tr("黒"), QColor(0x111111)},
        {tr("灰色"), QColor(0x7A8291)}, {tr("黄色"), QColor(0xFFE45C)}, {tr("黄緑"), QColor(0xBDF27A)},
        {tr("水色"), QColor(0x9FE3FF)}, {tr("桃色"), QColor(0xFFB8D2)}, {tr("白"), QColor(0xFFFFFF)}};
    if (allowNone)
        menu->addAction(swatch({}), tr("なし"), this, [this] { choose({}); });
    for (const auto& [text, color] : colors)
        menu->addAction(swatch(color), text, this, [this, color = color] { choose(color); });
    menu->addSeparator();
    menu->addAction(tr("ほかの色…"), this, [this] {
        const QColor c = QColorDialog::getColor(m_color.isValid() ? m_color : QColor(Qt::black), window(), toolTip());
        if (c.isValid())
            choose(c);
    });
    setMenu(menu);
    setColor(allowNone ? QColor() : QColor(0xD2301F));
}

void ColorButton::setColor(const QColor& color)
{
    m_color = color;
    setIcon(swatch(color));
}

void ColorButton::choose(const QColor& color)
{
    setColor(color);
    emit colorChosen(color);
}

QIcon ColorButton::swatch(const QColor& color) const
{
    QPixmap pixmap(40, 40);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(theme::colors().mutedText, 2));
    p.setBrush(color.isValid() ? QBrush(color) : QBrush(Qt::NoBrush));
    p.drawRoundedRect(4, 4, 32, 32, 6, 6);
    if (!color.isValid())
        p.drawLine(8, 32, 32, 8);
    p.end();
    return pixmap;
}

void ColorButton::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::PaletteChange)
        setIcon(swatch(m_color));
    QToolButton::changeEvent(event);
}

} // namespace pagiseal::app
