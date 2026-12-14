#include "app/MarkBar.h"

#include "app/ColorButton.h"
#include "app/ImageFile.h"
#include "app/PageView.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"
#include "app/ToolDialog.h"

#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCheckBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QMessageBox>
#include <QPainter>
#include <QStandardPaths>
#include <QToolButton>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QMap>
#include <QSettings>

namespace pagiseal::app {

using pdf::MarkType;

namespace {

const char* const kIcons[] = {"select", "text", "highlight", "underline", "strikeout", "note", "pen", "line", "arrow", "rectangle", "ellipse", "callout", "polygon", "polyline", "distance", "area", "check-mark", "picture-mark"};

Tool toolOf(const stamp::MarkSpec& spec)
{
    if (spec.isSign())
        return Tool::Sign;
    const bool arrow = spec.arrow, measures = spec.perPoint > 0;
    switch (spec.type) {
    case MarkType::Text: return spec.isCallout() ? Tool::Callout : Tool::Text;
    case MarkType::Polygon: return measures ? Tool::Area : Tool::Polygon;
    case MarkType::PolyLine: return Tool::PolyLine;
    case MarkType::Note: return Tool::Note;
    case MarkType::Highlight: return Tool::Highlight;
    case MarkType::Underline: return Tool::Underline;
    case MarkType::StrikeOut: return Tool::StrikeOut;
    case MarkType::Ink: return Tool::Ink;
    case MarkType::Line: return measures ? Tool::Distance : arrow ? Tool::Arrow : Tool::Line;
    case MarkType::Rectangle: return Tool::Rectangle;
    case MarkType::Ellipse: return Tool::Ellipse;
    default: return Tool::Select;
    }
}

QIcon signIcon(stamp::Sign sign, int side, double ratio)
{
    QIcon icon;
    for (const auto& [state, color] : {std::pair(QIcon::Off, theme::colors().text), std::pair(QIcon::On, QColor(Qt::white))}) {
        QPixmap picture(QSize(side, side) * ratio);
        picture.setDevicePixelRatio(ratio);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        stamp::drawSign(sign, {double(side), double(side)}, color).paint(painter);
        painter.end();
        icon.addPixmap(picture, QIcon::Normal, state);
    }
    return icon;
}

} // namespace

MarkBar::MarkBar(QWidget* parent) : ToolStrip(parent)
{
    m_group = new QActionGroup(this);
    // メニューに出す名前と、ボタンに出す短い名前
    const std::pair<QString, QString> names[] = {
        {tr("選ぶ"), {}}, {tr("文字を書く"), {}}, {tr("蛍光ペン"), {}}, {tr("下線"), {}}, {tr("取り消し線"), {}}, {tr("ふせん"), {}},
        {tr("手書き"), {}}, {tr("直線"), {}}, {tr("矢印"), {}}, {tr("四角"), {}}, {tr("丸"), {}},
        {tr("吹き出し（指す場所から引く）"), tr("吹き出し")}, {tr("多角形（ダブルクリックで終わる）"), tr("多角形")},
        {tr("折れ線（ダブルクリックで終わる）"), tr("折れ線")}, {tr("長さを測る"), {}}, {tr("面積を測る（ダブルクリックで終わる）"), tr("面積を測る")}, {tr("チェックや ○ × の印を付ける"), tr("チェック・○×")},
        {tr("画像を貼る…"), tr("画像を貼る")}};
    for (int i = 0; i < int(std::size(names)); ++i) {
        auto* a = new QAction(names[i].first, this);
        if (!names[i].second.isEmpty())
            a->setIconText(names[i].second);
        a->setCheckable(true);
        a->setData(i);
        a->setObjectName(QStringLiteral("mark-") + kIcons[i]);
        m_group->addAction(a);
        m_tools.append(a);
        connect(a, &QAction::triggered, this, [this, i] { choose(Tool(i)); });
    }
    // よく使うものから並べる
    for (const int i : {0, -1, 1, 16, 17, 5, -1, 2, 3, 4, -1, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15})
        i < 0 ? addGap() : void(addTool(m_tools[i]));

    m_panel = new QWidget;
    auto* layout = new QVBoxLayout(m_panel);
    layout->setContentsMargins({});
    auto* title = new QLabel(tr("書き込みの設定"));
    title->setObjectName("panelTitle");
    layout->addWidget(title);
    m_hint = new QLabel;
    m_hint->setObjectName("quiet");
    m_hint->setWordWrap(true);
    layout->addWidget(m_hint);
    m_rows = new QFormLayout;
    m_rows->setVerticalSpacing(theme::kPadding);
    m_rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layout->addLayout(m_rows);
    layout->addStretch();

    m_signs = new QWidget;
    auto* grid = new QGridLayout(m_signs);
    grid->setContentsMargins({});
    const QString signNames[] = {tr("チェック"), tr("レ点"), tr("バツ"), tr("丸"), tr("二重丸"), tr("三角"), tr("黒丸"), tr("塗りつぶし")};
    auto* signGroup = new QButtonGroup(this);
    for (int i = 0; i < stamp::kSignCount; ++i) {
        auto* button = new QToolButton;
        button->setText(signNames[i]);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setCheckable(true);
        button->setIconSize({theme::kToolIcon, theme::kToolIcon});
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        signGroup->addButton(button);
        grid->addWidget(button, i / 3, i % 3);
        m_signButtons.append(button);
        connect(button, &QToolButton::clicked, this, [this, i] { chooseSign(stamp::Sign(i + 1)); });
    }
    m_rows->addRow(m_signs);
    m_color = new ColorButton(tr("色"));
    m_rows->addRow(tr("色"), m_color);
    m_fill = new ColorButton(tr("塗りの色"), true);
    m_rows->addRow(tr("塗りの色"), m_fill);
    m_width = new QDoubleSpinBox;
    m_width->setRange(0.25, 30);
    m_width->setSingleStep(0.5);
    m_width->setDecimals(2);
    m_width->setSuffix(" pt");
    m_rows->addRow(tr("線の太さ"), m_width);
    m_font = new QFontComboBox;
    m_font->setWritingSystem(QFontDatabase::Japanese);
    m_font->setEditable(false);
    m_font->setMinimumWidth(120);
    m_font->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_rows->addRow(tr("書体"), m_font);
    m_fontSize = new QDoubleSpinBox;
    m_fontSize->setRange(4, 400);
    m_fontSize->setDecimals(1);
    m_fontSize->setSuffix(" pt");
    m_rows->addRow(tr("大きさ"), m_fontSize);
    m_bold = new QCheckBox(tr("太字にする"));
    m_rows->addRow(m_bold);
    m_writing = new WritingSwitch;
    m_rows->addRow(tr("向き"), m_writing);
    m_fitSign = new QCheckBox(tr("枠の大きさに合わせる"));
    m_fitSign->setChecked(QSettings().value("marks/fitSign", true).toBool());
    m_fitSign->setToolTip(tr("チェック欄の四角の中をクリックすると、その大きさに合わせて真ん中に付けます"));
    connect(m_fitSign, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("marks/fitSign", on);
        if (m_view && m_view->marks()->tool() == Tool::Sign)
            m_view->marks()->setSign(savedSign(), on);
    });
    m_rows->addRow(m_fitSign);
    m_opacity = new QDoubleSpinBox;
    m_opacity->setRange(10, 100);
    m_opacity->setSingleStep(10);
    m_opacity->setDecimals(0);
    m_opacity->setSuffix(QStringLiteral(" %"));
    m_rows->addRow(tr("濃さ"), m_opacity);
    m_scale = new QPushButton(tr("図面の縮尺を決める…"));
    connect(m_scale, &QPushButton::clicked, this, &MarkBar::askScale);
    m_rows->addRow(m_scale);

    const auto edited = [this] { styleEdited(); };
    connect(m_color, &ColorButton::colorChosen, this, edited);
    connect(m_fill, &ColorButton::colorChosen, this, edited);
    connect(m_width, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_font, &QFontComboBox::currentFontChanged, this, edited);
    connect(m_fontSize, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_opacity, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_bold, &QCheckBox::toggled, this, edited);
    connect(m_writing, &WritingSwitch::changed, this, edited);
    refreshIcons();
    sync();
}

void MarkBar::refreshIcons()
{
    m_writing->refreshIcons();
    for (int i = 0; i < m_tools.size(); ++i)
        m_tools[i]->setIcon(theme::icon(kIcons[i]));
    for (int i = 0; i < m_signButtons.size(); ++i)
        m_signButtons[i]->setIcon(signIcon(stamp::Sign(i + 1), theme::kToolIcon, devicePixelRatioF()));
}

void MarkBar::setView(PageView* view)
{
    if (view == m_view)
        return;
    if (m_view) {
        m_view->marks()->disconnect(this);
        m_view->disconnect(this);
    }
    m_view = view;
    if (view) {
        connect(view, &PageView::inputStyled, this, [](const stamp::MarkSpec& spec) { saveStyle(toolOf(spec), spec.style); });
        connect(view->marks(), &MarkLayer::toolChanged, this, &MarkBar::sync);
        connect(view->marks(), &MarkLayer::selectionChanged, this, &MarkBar::sync);
    }
    sync();
}

void MarkBar::choose(Tool tool)
{
    if (!m_view)
        return;
    m_view->finishInput();
    if (tool == Tool::Picture) {
        choosePicture();
        return;
    }
    MarkLayer* marks = m_view->marks();
    if (tool == Tool::Highlight || tool == Tool::Underline || tool == Tool::StrikeOut) {
        marks->clearSelection();
        marks->setStyle(savedStyle(tool));
        m_view->markSelection(tool);
    } else {
        applyScale();
        if (tool == Tool::Sign)
            marks->setSign(savedSign(), m_fitSign->isChecked());
        marks->setTool(tool);
        if (tool != Tool::Select)
            marks->setStyle(savedStyle(tool));
    }
    sync();
    m_view->setFocus();
}

stamp::Sign MarkBar::savedSign() { return stamp::Sign(std::clamp(QSettings().value("marks/sign", 1).toInt(), 1, stamp::kSignCount)); }

void MarkBar::chooseSign(stamp::Sign sign)
{
    QSettings().setValue("marks/sign", int(sign));
    if (!m_view)
        return;
    MarkLayer* marks = m_view->marks();
    if (marks->selected() && marks->selected()->spec && marks->selected()->spec->isSign())
        marks->changeSign(sign);
    else
        marks->setSign(sign, m_fitSign->isChecked());
    sync();
    m_view->setFocus();
}

void MarkBar::choosePicture()
{
    const QPointer<PageView> view = m_view;
    const QString folder = QSettings().value("marks/pictureFolder", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QString path = QFileDialog::getOpenFileName(window(), tr("貼る画像を選ぶ"), folder, imageFilter());
    if (!path.isEmpty() && view && view == m_view) {
        QSettings().setValue("marks/pictureFolder", QFileInfo(path).absolutePath());
        startPicture(path);
    }
    sync(); // やめたときに、ボタンを元に戻す
}

void MarkBar::startPicture(const QString& path)
{
    if (!m_view)
        return;
    try {
        QSize pixels;
        const QByteArray file = loadPicture(path, &pixels);
        m_view->marks()->setPicture(file, PageView::pictureSize(pixels));
        m_view->setFocus();
    } catch (const std::exception& e) {
        QMessageBox::warning(window(), tr("画像を貼る"), QString::fromUtf8(e.what()));
    }
}

// 今の道具か、選んでいる注釈に合わせて、設定欄を出し分ける
void MarkBar::sync()
{
    setEnabled(m_view != nullptr);
    m_panel->setEnabled(m_view != nullptr);
    const Tool tool = m_view ? m_view->marks()->tool() : Tool::Select;
    for (QAction* a : m_tools)
        a->setChecked(a->data().toInt() == int(tool));
    Tool shown = tool;
    stamp::MarkStyle style = savedStyle(tool);
    if (m_view && m_view->marks()->selected() && m_view->marks()->selected()->spec) {
        const stamp::MarkSpec& spec = *m_view->marks()->selected()->spec;
        shown = toolOf(spec);
        style = spec.style;
        if (spec.isPicture())
            shown = Tool::Picture;
    }
    m_styleTool = shown;
    const bool text = shown == Tool::Text || shown == Tool::Callout;
    const bool box = shown == Tool::Rectangle || shown == Tool::Ellipse || shown == Tool::Polygon || shown == Tool::Area;
    const bool line = box || shown == Tool::Ink || shown == Tool::Line || shown == Tool::Arrow || shown == Tool::PolyLine || shown == Tool::Distance || shown == Tool::Callout;
    const bool mark = shown == Tool::Highlight || shown == Tool::Underline || shown == Tool::StrikeOut;
    const bool sign = shown == Tool::Sign;
    const stamp::Sign signShape = m_view && m_view->marks()->selected() && m_view->marks()->selected()->spec && sign ? m_view->marks()->selected()->spec->sign : savedSign();
    for (int i = 0; i < m_signButtons.size(); ++i)
        m_signButtons[i]->setChecked(i + 1 == int(signShape));
    m_rows->setRowVisible(m_signs, sign);
    m_rows->setRowVisible(m_fitSign, sign && tool == Tool::Sign);
    m_rows->setRowVisible(m_color, text || line || mark || sign);
    m_rows->setRowVisible(m_fill, box || text);
    m_rows->setRowVisible(m_width, line);
    m_rows->setRowVisible(m_font, text);
    m_rows->setRowVisible(m_fontSize, text || sign);
    m_rows->setRowVisible(m_bold, text);
    m_rows->setRowVisible(m_writing, text);
    m_rows->setRowVisible(m_scale, shown == Tool::Distance || shown == Tool::Area);
    m_rows->setRowVisible(m_opacity, text || line);
    const bool own = m_view && m_view->marks()->selected();
    m_hint->setText(theme::note(own                            ? tr("選んでいる書き込みの設定です。紙面の上で動かしたり、Delete キーで消したりできます。")
                    : tool == Tool::Select         ? tr("上の道具を選ぶと、ここで色や太さを変えられます。\n\n書いたものを直すときは［選ぶ］を押して、紙面の書き込みをクリックします。")
                    : sign                         ? tr("形を選び、紙面の付けたい場所をクリックしてください。続けて付けられます。\n\nやめるときは Esc キーか［選ぶ］を押します。")
                    : tool == Tool::Picture        ? tr("紙面の、画像を貼りたい場所をクリックしてください。貼ったあとで、動かしたり、角を引いて大きさを変えたりできます。")
                    : mark                         ? tr("紙面の文字を、マウスでなぞってください。横書きも縦書きも、同じように付けられます。\n\n読み取った書類のように文字を選べないところでは、付けたい範囲を囲みます。縦長に囲むと、線は右側に付きます。")
                    : text || tool == Tool::Note   ? tr("紙面の、書きたい場所をクリックしてください。")
                    : tool == Tool::Polygon || tool == Tool::PolyLine || tool == Tool::Area ? tr("角の場所を順にクリックし、最後はダブルクリックで終わります。")
                                                   : tr("紙面の上を、マウスのボタンを押したまま動かしてください。")));

    m_loading = true;
    m_color->setColor(style.color);
    m_fill->setColor(style.fill);
    m_width->setValue(style.lineWidth);
    m_font->setCurrentFont(QFont(style.font));
    m_fontSize->setValue(style.fontSize);
    m_bold->setChecked(style.bold);
    m_writing->setVertical(style.vertical);
    m_opacity->setValue(style.opacity * 100);
    m_loading = false;
}

void MarkBar::styleEdited()
{
    if (m_loading || !m_view)
        return;
    stamp::MarkStyle style;
    style.color = m_color->color();
    style.fill = m_fill->color();
    style.lineWidth = m_width->value();
    style.font = m_font->currentFont().family();
    style.fontSize = m_fontSize->value();
    style.bold = m_bold->isChecked();
    style.vertical = m_writing->isVertical();
    style.opacity = m_opacity->value() / 100;
    saveStyle(m_styleTool, style);
    m_view->marks()->setStyle(style);
}

void MarkBar::applyScale()
{
    const QSettings settings;
    static const QMap<QString, double> kMillimetres{{"mm", 1}, {"cm", 10}, {"m", 1000}, {"km", 1'000'000}};
    const QString unit = settings.value("measure/unit", "mm").toString();
    const double scale = std::max(0.0001, settings.value("measure/scale", 1).toDouble());
    m_view->marks()->setMeasure(25.4 / 72 * scale / kMillimetres.value(unit, 1), kMillimetres.contains(unit) ? unit : QStringLiteral("mm"));
}

void MarkBar::askScale()
{
    if (!m_view)
        return;
    QSettings settings;
    ToolDialog dialog(this, tr("縮尺"), tr("決定"));
    auto* scale = new QDoubleSpinBox;
    scale->setRange(0.001, 10'000'000);
    scale->setDecimals(3);
    scale->setPrefix("1 : ");
    scale->setValue(settings.value("measure/scale", 1).toDouble());
    auto* unit = new QComboBox;
    unit->addItems({"mm", "cm", "m", "km"});
    unit->setCurrentText(settings.value("measure/unit", "mm").toString());
    dialog.rows()->addRow(tr("縮尺"), scale);
    dialog.rows()->addRow(tr("単位"), unit);
    dialog.addNote(tr("縮尺が 1:100 の図面なら、100 を入れます。紙の大きさが元の図面と違う PDF では、正しく測れません。"));
    if (!dialog.run())
        return;
    settings.setValue("measure/scale", scale->value());
    settings.setValue("measure/unit", unit->currentText());
    applyScale();
}

// 道具ごとに、前に使った色や太さを覚える
stamp::MarkStyle MarkBar::savedStyle(Tool tool)
{
    stamp::MarkStyle s;
    if (tool == Tool::Highlight)
        s.color = QColor(0xFFE45C);
    if (tool == Tool::Distance || tool == Tool::Area)
        s.lineWidth = 1;
    if (tool == Tool::Sign) {
        s.color = QColor(0x111111);
        s.fontSize = 14;
    }
    if (tool == Tool::Text || tool == Tool::Callout)
        s.color = QColor(0x111111);
    const QSettings settings;
    const QString key = QStringLiteral("marks/%1/").arg(int(tool));
    s.color = QColor(settings.value(key + "color", s.color.name()).toString());
    s.fill = QColor(settings.value(key + "fill").toString());
    s.lineWidth = settings.value(key + "width", s.lineWidth).toDouble();
    s.opacity = settings.value(key + "opacity", 1).toDouble();
    s.font = settings.value(key + "font", s.font).toString();
    s.fontSize = settings.value(key + "size", s.fontSize).toDouble();
    s.bold = settings.value(key + "bold", false).toBool();
    s.vertical = settings.value(key + "vertical", false).toBool();
    return s;
}

void MarkBar::saveStyle(Tool tool, const stamp::MarkStyle& s)
{
    QSettings settings;
    const QString key = QStringLiteral("marks/%1/").arg(int(tool));
    settings.setValue(key + "color", s.color.name());
    settings.setValue(key + "fill", s.fill.isValid() ? s.fill.name() : QString());
    settings.setValue(key + "width", s.lineWidth);
    settings.setValue(key + "opacity", s.opacity);
    settings.setValue(key + "font", s.font);
    settings.setValue(key + "size", s.fontSize);
    settings.setValue(key + "bold", s.bold);
    settings.setValue(key + "vertical", s.vertical);
}

} // namespace pagiseal::app
