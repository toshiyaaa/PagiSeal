#include "app/EditBar.h"

#include "app/ColorButton.h"
#include "app/ConvertTools.h"
#include "app/DocumentTab.h"
#include "app/FormTools.h"
#include "app/ImageFile.h"
#include "app/PageView.h"
#include "app/Setup.h"
#include "app/TextFormatBar.h"
#include "app/TextPicker.h"
#include "app/Theme.h"
#include "core/pdf/Links.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QMenu>
#include <QMessageBox>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace pagiseal::app {

using pdf::FieldType;

namespace {

// 書体の名前を、その書体で見せる
class FontDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        return {QStyledItemDelegate::sizeHint(option, index).width(), index.data(Qt::AccessibleDescriptionRole) == "separator" ? 9 : option.fontMetrics.height() + 14};
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (const QVariant font = index.data(Qt::UserRole + 1); font.isValid()) {
            QFont f = font.value<QFont>();
            f.setPointSizeF(option->font.pointSizeF() * 1.1);
            option->font = f;
            option->fontMetrics = QFontMetrics(f);
        }
    }
};

} // namespace

static const FontFamily* familyAt(const std::vector<FontFamily>& files, const QVariant& data)
{
    bool ok = false;
    const int i = data.toInt(&ok);
    if (!ok || i < 0)
        return nullptr;
    const size_t at = size_t(i), count = files.size();
    return at < count ? &files[at] : at - count < installedFonts().size() ? &installedFonts()[at - count] : nullptr;
}

EditBar::EditBar(std::function<ToolContext()> tools, QWidget* parent) : ToolStrip(parent), m_tools(std::move(tools))
{

    m_content = new QAction(tr("文字と画像を直す"), this);
    m_form = new QAction(tr("フォームを作る"), this);
    for (QAction* a : {m_content, m_form}) {
        a->setCheckable(true);
        connect(a, &QAction::triggered, this, [this, a](bool on) {
            if (m_view) {
                m_view->finishInput();
                m_view->editing()->setMode(!on ? EditMode::View : a == m_content ? EditMode::Content : EditMode::Form);
                m_view->setFocus();
            }
            sync();
        });
    }
    m_icons = {{m_content, "edit-text"}, {m_form, "form"}};

    const auto edit = [this] { return m_view->editing(); };
    m_paragraph = add(m_contentActions, tr("段落ごと"), "paragraph", [this, edit] { edit()->setParagraphMode(m_paragraph->isChecked()); showSelection(); m_view->viewport()->update(); });
    m_paragraph->setCheckable(true);
    m_paragraph->setToolTip(tr("1 行ずつではなく、段落をまとめて直し、折り返しをやり直す"));
    add(m_contentActions, tr("文字を足す"), "text", [this, edit] { edit()->startAddingText(newTextStyle()); showSelection(); })
        ->setToolTip(tr("紙面をクリックした場所に、本文として文字を書く"));
    add(m_contentActions, tr("画像を入れる"), "image", [this] { insertImage(m_tools()); });
    add(m_contentActions, tr("リンクを作る"), "link", [this] { insertLink(m_tools()); });
    add(m_contentActions, tr("探して置き換え"), "find-replace", [this] { replaceAllText(m_tools()); });
    add(m_contentActions, tr("Word で書き直す"), "word", [this] { rewriteInOffice(m_tools()); })
        ->setToolTip(tr("Word に変換して大きく書き直す。元の PDF は変わりません"));

    m_panel = new QWidget;
    auto* outer = new QVBoxLayout(m_panel);
    outer->setContentsMargins({});
    m_pages = new QStackedWidget;
    outer->addWidget(m_pages);
    const auto page = [this](const QString& heading, QLabel*& hint) {
        auto* w = new QWidget;
        auto* layout = new QVBoxLayout(w);
        layout->setContentsMargins({});
        auto* title = new QLabel(heading);
        title->setObjectName("panelTitle");
        layout->addWidget(title);
        hint = new QLabel;
        hint->setObjectName("quiet");
        hint->setWordWrap(true);
        layout->addWidget(hint);
        m_pages->addWidget(w);
        return layout;
    };
    QVBoxLayout* content = page(tr("文字の設定"), m_contentHint);
    auto* rows = new QFormLayout;
    rows->setVerticalSpacing(theme::kPadding);
    rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    content->addLayout(rows);
    content->addStretch();
    QVBoxLayout* form = page(tr("入力欄"), m_formHint);
    form->addStretch();

    m_font = new QComboBox;
    m_font->setItemDelegate(new FontDelegate(m_font));
    m_font->setMaxVisibleItems(14);
    m_font->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_font->setMinimumContentsLength(9);
    m_font->setToolTip(tr("PC に入っている書体。PDF に入れることが許されていない書体は出しません"));
    rows->addRow(tr("書体"), m_font);
    m_face = new QComboBox;
    rows->addRow(tr("太さ"), m_face);
    m_size = new QDoubleSpinBox;
    m_size->setRange(1, 400);
    m_size->setDecimals(1);
    m_size->setValue(12);
    m_size->setSuffix(" pt");
    m_size->setKeyboardTracking(false);
    rows->addRow(tr("大きさ"), m_size);
    m_color = new ColorButton(tr("文字の色"));
    m_color->setColor(QColor(0x11, 0x11, 0x11));
    rows->addRow(tr("色"), m_color);
    connect(m_font, &QComboBox::activated, this, [this](int i) {
        if (m_font->itemData(i) == "?") {
            const QString file = QFileDialog::getOpenFileName(this, tr("フォントのファイル"), {}, tr("フォント") + " (*.ttf *.otf *.ttc)");
            std::vector<FontFamily> read = file.isEmpty() ? std::vector<FontFamily>() : readFontFile(file);
            if (read.empty()) {
                if (!file.isEmpty())
                    QMessageBox::warning(this, tr("書体"), tr("この書体は使えません。\n読めないファイルか、PDF に入れることが許されていない書体です。"));
                m_font->setCurrentIndex(0);
                showFaces(400);
                return;
            }
            QFontDatabase::addApplicationFont(file);
            m_fromFiles.insert(m_fromFiles.begin(), read.begin(), read.end());
            fillFonts();
            m_font->setCurrentIndex(1);
        }
        showFaces(400);
        if (const FontFace* face = chosenFace())
            restyle({.font = face->file, .screen = face->screen});
    });
    connect(m_face, &QComboBox::activated, this, [this] {
        if (const FontFace* face = chosenFace())
            restyle({.font = face->file, .screen = face->screen});
    });
    connect(m_size, &QDoubleSpinBox::valueChanged, this, [this] { restyle({.size = m_size->value()}); });
    connect(m_color, &ColorButton::colorChosen, this, [this] { restyle({.color = m_color->color()}); });
    m_writing = new WritingSwitch;
    rows->addRow(tr("向き"), m_writing);
    connect(m_writing, &WritingSwitch::changed, this, &EditBar::turn);
    // 紙面に出すほう。書体の一覧は、右の欄と同じものを使う
    auto* fonts = new QComboBox;
    fonts->setModel(m_font->model());
    fonts->setItemDelegate(new FontDelegate(fonts));
    fonts->setMaxVisibleItems(14);
    fonts->view()->setMinimumWidth(300);
    m_format = new TextFormatBar(fonts, this);
    connect(fonts, &QComboBox::activated, this, [this](int i) {
        m_font->setCurrentIndex(i);
        emit m_font->activated(i);
        mirror();
        if (m_view && m_view->editing()->input())
            m_view->editing()->input()->setFocus(); // 選んだら、続けて打てるようにする
    });
    connect(m_format->size(), &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (m_loading)
            return;
        if (m_view && m_view->editing()->typingField())
            m_view->editing()->restyle({.size = v});
        else
            m_size->setValue(v);
    });
    connect(m_format->bold(), &QToolButton::clicked, this, [this](bool on) {
        const FontFamily* family = familyAt(m_fromFiles, m_font->currentData());
        if (!family)
            return;
        const auto far = [&](int i) {
            const FontFace& f = family->faces[size_t(i)];
            return std::abs(f.weight - (on ? 700 : 400)) + (f.italic ? 1000 : 0);
        };
        int best = 0;
        for (int i = 1; i < int(family->faces.size()); ++i)
            if (far(i) < far(best))
                best = i;
        m_face->setCurrentIndex(best);
        emit m_face->activated(best);
    });
    connect(m_format->color(), &ColorButton::colorChosen, this, [this](const QColor& c) {
        m_color->setColor(c);
        restyle({.color = c});
    });
    connect(m_format->writing(), &WritingSwitch::changed, this, &EditBar::turn);
    connect(m_format, &TextFormatBar::moved, this, [this](QPoint by) {
        if (m_view)
            m_view->editing()->moveInput(by);
    });
    connect(m_format, &TextFormatBar::finished, this, [this] {
        if (m_view)
            m_view->finishInput();
    });
    m_spacing = new QDoubleSpinBox;
    m_spacing->setRange(-20, 50);
    m_spacing->setDecimals(1);
    m_spacing->setSingleStep(0.5);
    m_spacing->setSuffix(" pt");
    m_spacing->setToolTip(tr("文字の間を広げる・詰める"));
    m_spacing->setKeyboardTracking(false);
    rows->addRow(tr("字の間"), m_spacing);
    connect(m_spacing, &QDoubleSpinBox::valueChanged, this, [this](double v) { restyle({.spacing = v}); });
    m_pitch = new QDoubleSpinBox;
    m_pitch->setRange(0.8, 5);
    m_pitch->setDecimals(2);
    m_pitch->setSingleStep(0.1);
    m_pitch->setValue(1.5);
    m_pitch->setToolTip(tr("行の間隔（文字の大きさの何倍か）。［段落ごと］のときに使えます"));
    m_pitch->setKeyboardTracking(false);
    rows->addRow(tr("行の間"), m_pitch);
    connect(m_pitch, &QDoubleSpinBox::valueChanged, this, [this](double v) { restyle({.pitch = v}); });
    using Align = pdf::TextEditOptions::Align;
    const std::tuple<QString, QString, Align> aligns[] = {{tr("左にそろえる"), "align-left", Align::Left}, {tr("中央にそろえる"), "align-center", Align::Center}, {tr("右にそろえる"), "align-right", Align::Right}};
    for (const auto& [text, icon, align] : aligns) {
        auto* button = new QToolButton;
        button->setText(text);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setToolTip(tr("［段落ごと］のときに使えます"));
        connect(button, &QToolButton::clicked, this, [this, align = align] { restyle({.align = align}); });
        rows->addRow(button);
        m_alignButtons.push_back(button);
        m_buttonIcons.emplace_back(button, icon);
    }

    const std::tuple<QString, QString, FieldType> fields[] = {
        {tr("文字の欄"), "field-text", FieldType::Text},     {tr("チェック"), "field-check", FieldType::Check},
        {tr("どれか 1 つ"), "field-radio", FieldType::Radio},   {tr("開いて選ぶ"), "field-combo", FieldType::Combo},
        {tr("一覧から選ぶ"), "field-list", FieldType::List},         {tr("署名欄"), "sign", FieldType::Signature}};
    for (const auto& [text, icon, type] : fields)
        add(m_formActions, text, icon, [this, type = type] { addField(type); });
    add(m_formActions, tr("自動で見つける"), "search", [this] { detectFields(m_tools()); })->setToolTip(tr("罫線や下線、□ から、入力欄の場所を探す"));
    m_fieldSettings = add(m_formActions, tr("欄の設定"), "settings", [this] {
        if (const pdf::Field* f = m_view->editing()->selectedField())
            editField(m_tools(), m_view->editing()->selectedPage(), *f);
    });
    add(m_formActions, tr("入力順"), "order", [this] { orderFields(m_tools()); });

    refreshIcons();
    sync();
}

QAction* EditBar::add(std::vector<QAction*>& group, const QString& text, const QString& icon, const std::function<void()>& run)
{
    auto* action = new QAction(text, this);
    action->setObjectName("edit-" + icon);
    addTool(action);
    m_icons.emplace_back(action, icon);
    group.push_back(action);
    connect(action, &QAction::triggered, this, [this, run] {
        if (!m_view)
            return;
        m_view->finishInput();
        run();
    });
    return action;
}

void EditBar::refreshIcons()
{
    m_writing->refreshIcons();
    m_format->refreshIcons();
    for (const auto& [action, name] : m_icons)
        action->setIcon(theme::icon(name));
    for (const auto& [button, name] : m_buttonIcons)
        button->setIcon(theme::icon(name));
}

void EditBar::attach(PageView* view, QObject* link)
{
    EditLayer* edit = view->editing();
    connect(edit, &EditLayer::fieldEditRequested, link, [this](int page, const pdf::Field& f) { editField(m_tools(), page, f); });
    connect(edit, &EditLayer::linkEditRequested, link, [this](int page, const pdf::Link& l) { editLink(m_tools(), page, l); });
    connect(edit, &EditLayer::imageReplaceRequested, link, [this, edit] {
        const QString file = QFileDialog::getOpenFileName(this, tr("差し替える画像"), {}, imageFilter());
        if (file.isEmpty())
            return;
        try {
            QSize size;
            pdf::ImageChange change;
            change.replacement = toBytes(loadImage(file, &size));
            edit->changeImage(change);
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("画像"), QString::fromUtf8(e.what()));
        }
    });
    connect(edit, &EditLayer::imageCopyRequested, link, [this, edit] {
        const pdf::PageImage* image = edit->selectedImage();
        if (!image)
            return;
        std::vector<unsigned char> data;
        std::string extension;
        m_tools().tab->perform([&, page = edit->selectedPage(), index = image->index](pdf::Document& d) { data = pdf::exportImage(d, page, index, &extension); });
        if (const QImage picture = QImage::fromData(toByteArray(data)); picture.isNull())
            QMessageBox::warning(this, tr("画像"), tr("この画像はコピーできません"));
        else if (!copyToClipboard(picture))
            QMessageBox::warning(this, tr("画像"), tr("ほかのアプリがクリップボードを使っているため、コピーできませんでした。もう一度お試しください"));
    });
    connect(edit, &EditLayer::imageExportRequested, link, [this, edit] {
        const pdf::PageImage* image = edit->selectedImage();
        const ToolContext tools = m_tools();
        if (!image)
            return;
        std::vector<unsigned char> data;
        std::string extension;
        QString error = tools.tab->perform([&, page = edit->selectedPage(), index = image->index](pdf::Document& d) { data = pdf::exportImage(d, page, index, &extension); });
        const QString ending = QString::fromStdString(extension);
        const QString path = error.isEmpty() ? askOutput(tools, tr("画像を取り出す"), tr("_画像"), tr("画像") + " (*" + ending + ')', ending) : QString();
        if (!path.isEmpty())
            try {
                writeFile(path, toByteArray(data));
            } catch (const std::exception& e) {
                error = QString::fromUtf8(e.what());
            }
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("画像"), error);
    });
}

void EditBar::setView(PageView* view)
{
    if (view == m_view)
        return;
    if (m_view) {
        m_view->finishInput();
        m_view->editing()->setStyleTools(nullptr, nullptr);
    }
    if (m_view)
        m_view->editing()->disconnect(m_color); // m_color を受け手にしてあるものだけを外す
    m_view = view;
    if (view) {
        view->editing()->setStyleTools(m_panel, m_format);
        connect(view->editing(), &EditLayer::typingChanged, m_color, [this] {
            mirror();
            updateHint();
        });
        connect(view->editing(), &EditLayer::changed, m_color, [this] { updateHint(); });
        connect(view->editing(), &EditLayer::modeChanged, m_color, [this] { sync(); });
        connect(view->editing(), &EditLayer::selectionChanged, m_color, [this] { showSelection(); });
    }
    sync();
}

void EditBar::sync()
{
    const EditMode mode = m_view ? m_view->editing()->mode() : EditMode::View;
    m_pages->setCurrentIndex(mode == EditMode::Form ? 1 : 0);
    m_panel->setEnabled(m_view);
    if (mode == EditMode::Content && m_font->count() == 0)
        fillFonts(); // 書体の一覧は、初めて使うときに調べる
    m_content->setEnabled(m_view);
    m_form->setEnabled(m_view);
    m_content->setChecked(mode == EditMode::Content);
    m_form->setChecked(mode == EditMode::Form);
    for (QAction* a : m_contentActions)
        a->setVisible(mode == EditMode::Content);
    for (QAction* a : m_formActions)
        a->setVisible(mode == EditMode::Form);
    if (m_view)
        m_paragraph->setChecked(m_view->editing()->paragraphMode());
    showSelection();
}

// 次に何をすればよいかを、今の状態に合わせて出す
void EditBar::updateHint()
{
    const EditLayer* edit = m_view ? m_view->editing() : nullptr;
    const bool line = edit && edit->selectedLine();
    m_contentHint->setText(theme::note(edit && edit->placingText() ? tr("文字を足したい場所をクリックします。もとの文字の上なら、その場所に続けて打てます。")
                                       : edit && edit->isTyping() ? tr("文字を打ち、終わったら［決定］を押します。")
                                       : line ? tr("もう一度クリックすると、文字を直せます。") : tr("紙面の文字をクリックして選び、もう一度クリックすると直せます。")));
}

void EditBar::showSelection()
{
    m_fieldSettings->setEnabled(m_view && m_view->editing()->selectedField());
    const pdf::TextLine* line = m_view ? m_view->editing()->selectedLine() : nullptr;
    const bool paragraph = line && m_view->editing()->paragraphMode();
    m_pitch->setEnabled(paragraph);
    for (QToolButton* b : m_alignButtons)
        b->setEnabled(paragraph);
    updateHint();
    m_formHint->setText(theme::note(m_view && m_view->editing()->selectedField() ? tr("選んでいる欄は、上の［欄の設定］で名前や大きさを変えられます。Delete キーで消せます。")
                                                                     : tr("上の道具を選び、欄を置きたい場所をマウスで囲みます。\n\n置いた欄は、クリックで選んで動かせます。")));
    m_writing->setVertical(line ? line->vertical : m_newVertical);
    if (!line)
        return;
    m_loading = true;
    m_spacing->setValue(line->spacing);
    if (const double pitch = m_view->editing()->selectedPitch(); pitch > 0)
        m_pitch->setValue(pitch);
    QString family;
    const FontFace* same = findFont(QString::fromStdString(line->font), &family);
    // 同じ書体が PC にあれば、その名前と太さを出す
    m_font->setCurrentIndex(same ? std::max(0, m_font->findText(family)) : 0);
    showFaces(same ? same->weight : 400);
    m_size->setValue(line->size);
    m_color->setColor(QColor(QRgb(0xFF000000u | line->color)));
    m_loading = false;
}

void EditBar::fillFonts()
{
    const QSignalBlocker quiet(m_font);
    m_font->clear();
    m_font->addItem(tr("元の書体のまま"), -1);
    int number = 0;
    const auto add = [&](const FontFamily& family) {
        const auto usual = std::min_element(family.faces.begin(), family.faces.end(), [](const FontFace& a, const FontFace& b) {
            return std::pair(a.italic, std::abs(a.weight - 400)) < std::pair(b.italic, std::abs(b.weight - 400)); });
        m_font->addItem(family.name, number++);
        m_font->setItemData(m_font->count() - 1, usual->screen, Qt::UserRole + 1);
    };
    for (const FontFamily& f : m_fromFiles)
        add(f);
    bool japanese = true;
    for (const FontFamily& f : installedFonts()) {
        if (japanese && !f.japanese)
            m_font->insertSeparator(m_font->count()); // ここから下は英字の書体
        japanese = f.japanese;
        add(f);
    }
    m_font->insertSeparator(m_font->count());
    m_font->addItem(tr("ファイルから選ぶ…"), "?");
    m_font->view()->setMinimumWidth(300);
    showFaces(400);
}

void EditBar::showFaces(int weight)
{
    const QSignalBlocker quiet(m_face);
    m_face->clear();
    const FontFamily* family = familyAt(m_fromFiles, m_font->currentData());
    if (family)
        for (const FontFace& face : family->faces) {
            m_face->addItem(face.style);
            const int best = m_face->currentIndex();
            if (best >= 0 && !face.italic && std::abs(face.weight - weight) < std::abs(family->faces[size_t(best)].weight - weight))
                m_face->setCurrentIndex(m_face->count() - 1);
        }
    m_face->setEnabled(family && family->faces.size() > 1);
}

const FontFace* EditBar::chosenFace() const
{
    const FontFamily* family = familyAt(m_fromFiles, m_font->currentData());
    const int i = m_face->currentIndex();
    return family && i >= 0 && size_t(i) < family->faces.size() ? &family->faces[size_t(i)] : nullptr;
}

ContentStyle EditBar::newTextStyle() const
{
    const FontFace* face = chosenFace();
    const FontFace plain = face ? *face : substituteFont({}, false, false);
    return {plain.file, m_size->value(), m_color->color(), plain.screen, m_newVertical};
}

void EditBar::restyle(const LineStyle& style)
{
    if (m_loading || !m_view)
        return;
    m_view->editing()->restyle(style);
    mirror();
}

void EditBar::turn(bool vertical)
{
    if (!m_view)
        return;
    EditLayer* edit = m_view->editing();
    if (edit->addingText() || (!edit->isTyping() && !edit->selectedLine()))
        m_newVertical = vertical;
    edit->setVerticalText(vertical);
    mirror();
}

void EditBar::mirror()
{
    const EditLayer* edit = m_view ? m_view->editing() : nullptr;
    if (!edit)
        return;
    const bool loading = std::exchange(m_loading, true);
    const bool typing = edit->isTyping(), field = edit->typingField();
    if (typing && !field)
        m_writing->setVertical(edit->typingVertical());
    if (typing)
        m_format->setParts({.move = !field, .font = !field, .bold = !field, .color = !field});
    m_format->font()->setCurrentIndex(m_font->currentIndex());
    m_format->size()->setValue(field ? edit->typingSize() : m_size->value());
    m_format->color()->setColor(m_color->color());
    m_format->writing()->setVertical(typing ? edit->typingVertical() : m_writing->isVertical());
    const FontFamily* family = familyAt(m_fromFiles, m_font->currentData());
    const FontFace* face = chosenFace();
    m_format->bold()->setChecked(face && face->weight >= 600);
    m_format->bold()->setEnabled(family && family->faces.size() > 1);
    m_loading = loading;
}

void EditBar::addField(FieldType type)
{
    placeField(m_tools(), type);
}

// ---- 画像とリンク

void insertImage(const ToolContext& tools)
{
    const QString file = QFileDialog::getOpenFileName(tools.window, EditBar::tr("入れる画像"), {}, imageFilter());
    if (file.isEmpty())
        return;
    QSize pixels;
    std::vector<unsigned char> data;
    try {
        data = toBytes(loadImage(file, &pixels));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, EditBar::tr("画像"), QString::fromUtf8(e.what()));
        return;
    }
    PageView* view = tools.tab->view();
    view->editing()->askArea([worker = tools.tab->worker(), view, data, pixels](int page, const QRectF& area) {
        // 囲んだ範囲に収まる大きさ。クリックだけなら、ページの幅の 4 割
        const QSizeF sheet = view->pageSize(page);
        const bool dragged = area.width() > 5 && area.height() > 5;
        const QSizeF size = QSizeF(pixels).scaled(dragged ? area.size() : QSizeF(sheet.width() * 0.4, sheet.height() * 0.4), Qt::KeepAspectRatio);
        const QPointF at = dragged ? area.center() - QPointF(size.width(), size.height()) / 2 : area.topLeft();
        const fz_matrix m = fz_make_matrix(float(size.width()), 0, 0, float(size.height()), float(at.x()), float(at.y()));
        worker->edit([page, data, m](pdf::Document& d) { pdf::addImage(d, page, data, m); });
    });
}

namespace {

std::optional<pdf::Link> askLink(const ToolContext& tools, const pdf::Link& current)
{
    ToolDialog dialog(tools.window, EditBar::tr("リンク"), EditBar::tr("決定"));
    auto* web = new QRadioButton(EditBar::tr("Web ページやメール"));
    auto* address = new QLineEdit(QString::fromStdString(current.uri));
    address->setPlaceholderText(QStringLiteral("https://"));
    auto* inside = new QRadioButton(EditBar::tr("この PDF のページ"));
    auto* page = new QSpinBox;
    page->setRange(1, tools.tab->view()->pageCount());
    page->setValue(std::max(0, current.page) + 1);
    dialog.rows()->addRow(web, address);
    dialog.rows()->addRow(inside, page);
    (current.page >= 0 ? inside : web)->setChecked(true);
    const auto sync = [=] { address->setEnabled(web->isChecked()); page->setEnabled(inside->isChecked()); };
    QObject::connect(web, &QRadioButton::toggled, &dialog, sync);
    sync();
    QString uri;
    dialog.check = [&] {
        uri = address->text().trimmed();
        if (inside->isChecked())
            return true;
        if (uri.contains(u'@') && !uri.contains(u':'))
            uri.prepend("mailto:");
        else if (!uri.contains(u':'))
            uri.prepend("https://");
        const QUrl url(uri, QUrl::StrictMode);
        if (url.isValid() && QStringList{"http", "https", "mailto"}.contains(url.scheme().toLower()) && (!url.host().isEmpty() || !url.path().isEmpty()))
            return true;
        showInfo(&dialog, EditBar::tr("リンク"), EditBar::tr("行き先の書き方が正しくありません。例：https://example.com/"));
        return false;
    };
    if (!dialog.run())
        return std::nullopt;
    pdf::Link link = current;
    link.page = inside->isChecked() ? page->value() - 1 : -1;
    link.uri = inside->isChecked() ? std::string() : QUrl(uri).toEncoded().toStdString();
    return link;
}

} // namespace

void insertLink(const ToolContext& tools)
{
    const auto make = [tools](int page, const std::vector<fz_rect>& areas) {
        const auto link = askLink(tools, {});
        if (!link)
            return;
        tools.tab->worker()->edit([page, areas, link = *link](pdf::Document& d) {
            d.operation("リンクの作成", [&] {
                for (const fz_rect& r : areas) {
                    pdf::Link l = link;
                    l.area = r;
                    pdf::addLink(d, page, l);
                }
            });
        });
    };
    if (const auto selected = tools.tab->view()->selectionAreas(); selected.size() == 1) {
        make(selected.begin()->first, selected.begin()->second);
        return;
    }
    tools.tab->view()->editing()->askArea([make](int page, const QRectF& area) {
        if (area.width() > 2 && area.height() > 2)
            make(page, {{float(area.left()), float(area.top()), float(area.right()), float(area.bottom())}});
    });
}

void editLink(const ToolContext& tools, int page, const pdf::Link& link)
{
    if (const auto changed = askLink(tools, link))
        tools.tab->worker()->edit([page, index = link.index, changed = *changed](pdf::Document& d) {
            d.operation("リンクの変更", [&] {
                pdf::deleteLink(d, page, index);
                pdf::addLink(d, page, changed);
            });
        });
}

} // namespace pagiseal::app
