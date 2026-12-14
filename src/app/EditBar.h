#pragma once

#include "app/EditLayer.h"
#include "app/FontCatalog.h"
#include "app/ToolDialog.h"
#include "app/ToolStrip.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QStackedWidget;
class QToolButton;

namespace pagiseal::app {

class ColorButton;
struct LineStyle;

class TextFormatBar;
class WritingSwitch;

// 本文の編集と、フォームの作成の道具の列。編集の種類に合わせて中身が変わる。
// 書体や大きさの設定は、右の欄（panel）に出す
class EditBar : public ToolStrip {
    Q_OBJECT
public:
    explicit EditBar(std::function<ToolContext()> tools, QWidget* parent = nullptr);
    void setView(PageView* view);
    void attach(PageView* view, QObject* link); // link を消すと外れる。 紙面からの頼みごと（画像の差し替え、欄の設定など）をつなぐ
    void refreshIcons();

    const std::vector<QAction*>& contentTools() const { return m_contentActions; }
    const std::vector<QAction*>& formTools() const { return m_formActions; }
    QAction* contentMode() const { return m_content; }
    QAction* formMode() const { return m_form; }
    QWidget* panel() const { return m_panel; }

private:
    QAction* add(std::vector<QAction*>& group, const QString& text, const QString& icon, const std::function<void()>& run);
    void sync();
    void showSelection();
    void updateHint();
    void addField(pdf::FieldType type);
    void restyle(const LineStyle& style);
    void mirror(); // 紙面に出す書式の道具を、右の欄に合わせる
    void turn(bool vertical);
    void fillFonts();
    void showFaces(int weight); // 選んだ書体の太さを並べる
    const FontFace* chosenFace() const; // 「元の書体のまま」なら nullptr
    ContentStyle newTextStyle() const;

    std::function<ToolContext()> m_tools;
    QPointer<PageView> m_view;
    std::vector<QAction*> m_contentActions, m_formActions;
    std::vector<QToolButton*> m_alignButtons;
    std::vector<std::pair<QToolButton*, QString>> m_buttonIcons;
    QWidget* m_panel;
    QStackedWidget* m_pages;
    QLabel *m_contentHint, *m_formHint;
    std::vector<std::pair<QAction*, QString>> m_icons;
    QAction *m_content, *m_form, *m_paragraph, *m_fieldSettings;
    QComboBox *m_font, *m_face;
    WritingSwitch* m_writing;
    TextFormatBar* m_format; // 入力している間、紙面に出す。中身は右の欄とそろえる
    bool m_newVertical = false; // 次に足す文字の向き
    std::vector<FontFamily> m_fromFiles; // ファイルを選んで足した書体
    QDoubleSpinBox *m_size, *m_spacing, *m_pitch;
    ColorButton* m_color;
    bool m_loading = false;
};

void insertImage(const ToolContext& tools);
void insertLink(const ToolContext& tools);
void editLink(const ToolContext& tools, int page, const pdf::Link& link);

} // namespace pagiseal::app
