#include "app/Theme.h"

#include <QLabel>
#include <QApplication>
#include <QFile>
#include <QPainter>
#include <QPalette>
#include <QSettings>
#include <QProxyStyle>
#include <QStyleOption>
#include <QStyleFactory>
#include <QStyleHints>
#include <QSvgRenderer>

#include <cmath>

namespace pagiseal::app::theme {

namespace {

const Colors kLight{
    .window = QColor(0xFFFFFF), .panel = QColor(0xFFFFFF), .text = QColor(0x1B2226), .mutedText = QColor(0x4A565C), .line = QColor(0xC3CDD1), .accent = QColor(0x0E7268),
    .onAccent = QColor(0xFFFFFF), .canvas = QColor(0xD5DBDE), .pageEdge = QColor(0xA9B4B9), .selection = QColor(0xB5D0FF), .match = QColor(0xFFEB85),
    .currentMatch = QColor(0xFFB05C), .seal = QColor(0xD2301F), .bar = QColor(0xF1F4F5), .raised = QColor(0xEAF0F1), .hover = QColor(0xD6E1E3), .field = QColor(0xF3F6F7), .chosen = QColor(0x0E7268)};
const Colors kDark{
    .window = QColor(0x1C1F24), .panel = QColor(0x1C1F24), .text = QColor(0xE3E2E8), .mutedText = QColor(0xC4C6D0), .line = QColor(0x3E434C), .accent = QColor(0x2BD1BE),
    .onAccent = QColor(0x0E1A1C), .canvas = QColor(0x0D0F11), .pageEdge = QColor(0x05070B), .selection = QColor(0xB5D0FF), .match = QColor(0xFFEB85),
    .currentMatch = QColor(0xFFB05C), .seal = QColor(0xF0533F), .bar = QColor(0x16191D), .raised = QColor(0x252930), .hover = QColor(0x363A43), .field = QColor(0x121417), .chosen = QColor(0x14857A)};

Mode g_mode = Mode::System;

// 標準の描き方では、チェック欄と丸の枠が背景に溶け込んで見えにくい
class Style : public QProxyStyle {
public:
    Style() : QProxyStyle(QStyleFactory::create("Fusion")) {}
    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override
    {
        switch (metric) {
        case PM_IndicatorWidth: case PM_IndicatorHeight: case PM_ExclusiveIndicatorWidth: case PM_ExclusiveIndicatorHeight: return 20;
        default: return QProxyStyle::pixelMetric(metric, option, widget);
        }
    }
    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const override
    {
        const bool round = element == PE_IndicatorRadioButton;
        if (!round && element != PE_IndicatorCheckBox && element != PE_IndicatorItemViewItemCheck) {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }
        const Colors& c = colors();
        const bool on = option->state & State_On, enabled = option->state & State_Enabled;
        const double side = std::min(option->rect.width(), option->rect.height()) - 2.0;
        const QRectF box(QRectF(option->rect).center() - QPointF(side, side) / 2, QSizeF(side, side));
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setOpacity(enabled ? 1 : 0.45);
        painter->setPen(QPen(on || option->state & State_HasFocus ? c.accent : c.mutedText, 1.2));
        painter->setBrush(on ? c.accent : c.panel);
        round ? painter->drawEllipse(box) : painter->drawRoundedRect(box, 2.5, 2.5);
        painter->setPen(QPen(c.onAccent, side * 0.14, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (on && round) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(c.onAccent);
            painter->drawEllipse(box.center(), side * 0.2, side * 0.2);
        } else if (on) {
            painter->drawPolyline(QPolygonF({box.topLeft() + QPointF(0.24, 0.52) * side, box.topLeft() + QPointF(0.43, 0.71) * side, box.topLeft() + QPointF(0.77, 0.3) * side}));
        } else if (option->state & State_NoChange) {
            painter->setPen(QPen(c.accent, side * 0.14));
            painter->drawLine(box.center() - QPointF(side * 0.25, 0), box.center() + QPointF(side * 0.25, 0));
        }
        painter->restore();
    }
};

QByteArray tinted(const QString& name, const QColor& color)
{
    QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll().replace("currentColor", color.name().toLatin1());
}

} // namespace

// 環境によっては、明暗の指定が OS 側に受け付けられない。選んだ設定をそのまま使う
bool isDark()
{
    if (g_mode != Mode::System)
        return g_mode == Mode::Dark;
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

const Colors& light() { return kLight; }

const Colors& colors() { return isDark() ? kDark : kLight; }

Mode savedMode() { return Mode(qBound(0, QSettings().value("view/theme", 0).toInt(), 2)); }

void saveMode(Mode mode) { QSettings().setValue("view/theme", int(mode)); }

int savedTextSize() { return qBound(0, QSettings().value("view/textSize", 0).toInt(), 2); }

void saveTextSize(int size) { QSettings().setValue("view/textSize", size); }

int savedIconSize() { return qBound(0, QSettings().value("view/iconSize", 1).toInt(), 2); }

void saveIconSize(int size) { QSettings().setValue("view/iconSize", size); }

int toolIcon()
{
    constexpr int kSizes[] = {20, kToolIcon, 36};
    return kSizes[savedIconSize()];
}

// 平らな形にする。部品の色と形は、すべてここで決める
static QString sheet(const Colors& c)
{
    QString s = QStringLiteral(R"(
/* Windows では、これらの部品だけ OS の小さな文字になるので、そろえる */
QMenuBar, QMenu, QMessageBox, QMessageBox QLabel, QStatusBar, QStatusBar QLabel, QToolTip, QAbstractItemView, QHeaderView { font-family: "@family"; font-size: @sizept; }
QMenuBar { background: @bar; color: @text; padding: 2px 6px; }
QMenuBar::item { background: transparent; padding: 5px 11px; border-radius: 3px; }
QMenuBar::item:selected { background: @hover; }
QMenu { background: @panel; color: @text; border: 1px solid @line; padding: 5px; }
QMenu::item { padding: 8px 28px 8px 12px; border-radius: 3px; }
QMenu::item:selected { background: @chosen; color: #FFFFFF; }
QMenu::item:disabled { color: @faded; background: transparent; }
QMenu::separator { height: 1px; background: @line; margin: 5px 8px; }
QMenu::icon { padding-left: 8px; }

QToolButton { background: transparent; color: @text; border: 2px solid transparent; border-radius: 4px; padding: 2px 5px; }
QToolButton:hover { background: @hover; }
QToolButton:focus { border-color: @accent; }
QToolButton:checked, QToolButton:pressed { background: @chosen; color: #FFFFFF; }
QToolButton:disabled { color: @faded; background: transparent; }
QToolButton::menu-indicator { image: none; }

QPushButton { background: @raised; color: @text; border: 2px solid @line; border-radius: 4px; padding: 6px 16px; }
QPushButton:hover { background: @hover; }
QPushButton:pressed, QPushButton:checked { background: @chosen; color: #FFFFFF; }
QPushButton:focus { border-color: @accent; }
QPushButton:default { background: @chosen; border-color: @chosen; color: #FFFFFF; }
QPushButton:default:focus { border-color: @text; }
QPushButton:disabled { color: @faded; background: @raised; border-color: @raised; }
QPushButton::menu-indicator { image: url(:/icons/chevron-down-@tone.svg); width: 14px; height: 14px; subcontrol-position: right center; right: 6px; }

QLineEdit, QAbstractSpinBox, QComboBox { background: @field; color: @text; border: 1px solid @line; border-radius: 4px; padding: 5px 7px; min-height: 1.25em;
    selection-background-color: @chosen; selection-color: #FFFFFF; }
QLineEdit:focus, QAbstractSpinBox:focus, QComboBox:focus { border: 2px solid @accent; padding: 4px 6px; }
QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled { color: @faded; }
QAbstractSpinBox { padding-right: 28px; }
QAbstractSpinBox:focus { padding-right: 27px; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { width: 26px; border: none; background: @raised; subcontrol-origin: border; }
QAbstractSpinBox::up-button { subcontrol-position: top right; }
QAbstractSpinBox::down-button { subcontrol-position: bottom right; }
QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover { background: @hover; }
QAbstractSpinBox::up-arrow { image: url(:/icons/chevron-up-@tone.svg); width: 13px; height: 13px; }
QAbstractSpinBox::down-arrow { image: url(:/icons/chevron-down-@tone.svg); width: 13px; height: 13px; }
QComboBox { padding-right: 4px; combobox-popup: 0; }
QComboBox QLineEdit, QAbstractSpinBox QLineEdit { background: transparent; border: none; padding: 0; min-height: 0; }
QComboBox QLineEdit:focus, QAbstractSpinBox QLineEdit:focus { border: none; padding: 0; }
QComboBox::drop-down { width: 26px; border: none; }
QComboBox::down-arrow { image: url(:/icons/chevron-down-@tone.svg); width: 14px; height: 14px; }
QComboBox QAbstractItemView { background: @panel; color: @text; border: 1px solid @line; selection-background-color: @chosen; selection-color: #FFFFFF; }

QTabWidget::pane { border: none; }
QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: @muted; padding: 7px 12px; border: none; border-bottom: 3px solid transparent; }
QTabBar::tab:hover { background: @hover; }
QTabBar::tab:selected { color: @text; border-bottom-color: @accent; }
/* 開いている PDF のタブ。形と大きさは変えず、仕切りの線と色だけで見分けやすくする */
QTabBar#documentTabs::tab { color: @soft; border-right: 1px solid @thumb; padding-right: 11px; }
QTabBar#documentTabs::tab:last, QTabBar#documentTabs::tab:only-one { border-right-color: transparent; }
QTabBar#documentTabs::tab:selected { background: @tint; color: @text; }
QTabBar#documentTabs::scroller { width: 34px; }
QTabBar#documentTabs QToolButton { background: @raised; border: 1px solid @thumb; padding: 0; }
QTabBar#documentTabs QToolButton:hover { background: @hover; }
QTabBar#documentTabs QToolButton::left-arrow { image: url(:/icons/chevron-left-@tone.svg); width: 18px; height: 18px; }
QTabBar#documentTabs QToolButton::right-arrow { image: url(:/icons/chevron-right-@tone.svg); width: 18px; height: 18px; }
QTabBar#documentTabs QToolButton::left-arrow:disabled { image: url(:/icons/chevron-left-faded.svg); }
QTabBar#documentTabs QToolButton::right-arrow:disabled { image: url(:/icons/chevron-right-faded.svg); }
QTabBar#modeTabs::tab { padding: 9px 20px; border: none; border-top: 3px solid transparent; }
QTabBar#modeTabs::tab:selected { background: @raised; color: @accent; border-top-color: @accent; }
QTabWidget#sideTabs QTabBar::tab { padding: 7px 6px; }
QTabBar::close-button { image: url(:/icons/close-@tone.svg); width: 18px; height: 18px; subcontrol-position: right; }
QTabBar::close-button:hover { background: @hover; border-radius: 3px; }
QPushButton#primary { background: @chosen; border-color: @chosen; color: #FFFFFF; }
QPushButton#primary:focus { border-color: @text; }
pagiseal--app--ColorButton { background: @field; border: 1px solid @line; min-width: 56px; min-height: 30px; }
QDateTimeEdit::drop-down { width: 26px; border: none; background: @raised; }
QDateTimeEdit::down-arrow { image: url(:/icons/chevron-down-@tone.svg); width: 14px; height: 14px; }
QWidget#topArea, QWidget#sidePanel { background: @panel; }
QWidget#toolArea, QWidget#toolArea > QWidget { background: @raised; }
QLabel#panelTitle { color: @accent; font-weight: bold; }
QLabel#quiet { color: @muted; }
QListWidget#hits::item { padding: 7px 4px; }
QFrame#recentFrame { background: @panel; border: 1px solid @line; border-radius: 4px; }
QWidget#recentHead { background: @raised; border-bottom: 1px solid @line; }
QListWidget#recentRows { background: @panel; }
QFrame#formatBar { background: @raised; border: 2px solid @accent; border-radius: 5px; }
QToolButton#done { background: @chosen; color: #FFFFFF; padding: 5px 12px; }
QToolButton#done:hover { background: @accent; color: @on; }
QLabel#screenHint { background: @chosen; color: #FFFFFF; border: 2px solid #FFFFFF; border-radius: 8px; padding: 12px 26px; font-weight: bold; }
QFrame#aboutCard { background: @raised; border-radius: 4px; }
QLabel#aboutName { font-size: 34pt; font-weight: bold; }
QLabel#aboutError { color: @seal; }
QStatusBar { background: @bar; color: @muted; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: @muted; padding: 3px 8px; }
QToolTip { background: @panel; color: @text; border: 1px solid @line; padding: 5px; }

QScrollBar { background: @panel; border: none; }
QScrollBar:vertical { width: 18px; }
QScrollBar:horizontal { height: 18px; }
QScrollBar::handle { background: @thumb; border-radius: 5px; margin: 4px; }
QScrollBar::handle:vertical { min-height: 40px; }
QScrollBar::handle:horizontal { min-width: 40px; }
QScrollBar::handle:hover { background: @accent; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QSplitter::handle { background: @line; }
QHeaderView::section { background: @raised; color: @text; border: none; border-right: 1px solid @line; padding: 6px; }
)");
    const QString faded = isDark() ? QStringLiteral("#73757E") : QStringLiteral("#8A969B");
    const auto mix = [](const QColor& a, const QColor& b, double part) { // a に b を part の割合で混ぜる
        const auto one = [part](int x, int y) { return int(std::lround(x + (y - x) * part)); };
        return QColor(one(a.red(), b.red()), one(a.green(), b.green()), one(a.blue(), b.blue())).name();
    };
    const std::pair<const char*, QString> words[] = {
        {"@soft", mix(c.mutedText, c.text, 0.5)}, {"@tint", mix(c.window, c.accent, 0.15)},
        {"@family", QApplication::font().family()}, {"@size", QString::number(QApplication::font().pointSizeF())},
        {"@bar", c.bar.name()}, {"@text", c.text.name()}, {"@hover", c.hover.name()}, {"@panel", c.panel.name()}, {"@line", c.line.name()},
        {"@chosen", c.chosen.name()}, {"@faded", faded}, {"@accent", c.accent.name()}, {"@raised", c.raised.name()}, {"@field", c.field.name()},
        {"@muted", c.mutedText.name()}, {"@seal", c.seal.name()}, {"@on", c.onAccent.name()}, {"@tone", isDark() ? "dark" : "light"}, {"@thumb", isDark() ? "#565C68" : "#A3B0B5"}};
    for (const auto& [from, to] : words)
        s.replace(QLatin1String(from), to);
    return s;
}

void apply(Mode mode)
{
    g_mode = mode;
    QStyleHints* hints = QGuiApplication::styleHints();
    const Qt::ColorScheme wanted = mode == Mode::Light ? Qt::ColorScheme::Light
                                 : mode == Mode::Dark  ? Qt::ColorScheme::Dark
                                                       : Qt::ColorScheme::Unknown;
    hints->setColorScheme(wanted);
    static const bool styled = (QApplication::setStyle(new Style), true);
    Q_UNUSED(styled)

    QFont font = QApplication::font();
    constexpr double kPoints[] = {11, 12.5, 14};
    font.setPointSizeF(kPoints[savedTextSize()]);
    QApplication::setFont(font);

    const Colors& c = colors();
    QPalette p(c.raised, c.window); // 枠線や影の色も、この 2 色から決まる
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.panel);
    p.setColor(QPalette::AlternateBase, c.raised);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::PlaceholderText, c.mutedText);
    p.setColor(QPalette::Button, c.raised);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::ToolTipBase, c.panel);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::Highlight, c.chosen);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Accent, c.accent);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::Mid, c.line);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        QColor faded = c.mutedText;
        faded.setAlphaF(0.55f);
        p.setColor(QPalette::Disabled, role, faded);
    }
    QApplication::setPalette(p);
    qApp->setStyleSheet(sheet(c));
}

QString note(const QString& text)
{
    if (text.isEmpty())
        return {};
    return QStringLiteral("<p style='line-height:130%'>%1</p>").arg(text.toHtmlEscaped().replace("\n\n", "</p><p style='line-height:130%'>").replace("\n", "<br>"));
}

void setNote(QLabel* label, const QString& text)
{
    label->setWordWrap(true);
    label->setText(note(text));
    label->ensurePolished();
    label->setMinimumHeight(text.isEmpty() ? 0 : label->heightForWidth(std::max(label->minimumWidth(), label->isVisible() ? label->width() : 0)));
}

QIcon icon(const QString& name)
{
    QIcon result;
    const QColor faded = colors().mutedText;
    struct Look {
        QColor color;
        double opacity;
        QIcon::Mode mode;
        QIcon::State state;
    };
    const Look looks[] = {{colors().text, 1, QIcon::Normal, QIcon::Off}, {Qt::white, 1, QIcon::Normal, QIcon::On}, {faded, 0.5, QIcon::Disabled, QIcon::Off}, {Qt::white, 1, QIcon::Selected, QIcon::Off}};
    for (const int size : {16, 20, kToolIcon, 30, 36, kToolIcon * 3 / 2, kToolIcon * 2, kToolIcon * 3})
        for (const Look& look : looks) {
            QSvgRenderer renderer(tinted(name, look.color));
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setOpacity(look.opacity);
            renderer.render(&painter);
            painter.end();
            result.addPixmap(pixmap, look.mode, look.state);
        }
    return result;
}

} // namespace pagiseal::app::theme
