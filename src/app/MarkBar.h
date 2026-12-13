#pragma once

#include "app/MarkLayer.h"
#include "app/ToolStrip.h"

#include <QPointer>

class QActionGroup;
class QCheckBox;
class QDoubleSpinBox;
class QFontComboBox;
class QFormLayout;
class QLabel;
class QPushButton;
class QToolButton;

namespace pagiseal::app {

class ColorButton;
class PageView;
class WritingSwitch;

// 書き込みの道具の列。色・太さ・書体の設定は、右の欄（panel）に出す
class MarkBar : public ToolStrip {
    Q_OBJECT
public:
    explicit MarkBar(QWidget* parent = nullptr);
    void setView(PageView* view); // 今見ている紙面。なければ nullptr
    const QList<QAction*>& tools() const { return m_tools; }
    QWidget* panel() const { return m_panel; }
    void refreshIcons();
    void choosePicture();                    // ファイルを選び、次にクリックした場所に貼る
    void startPicture(const QString& path);

private:
    void choose(Tool tool);
    void sync();
    void styleEdited();
    void chooseSign(stamp::Sign sign);
    static stamp::Sign savedSign();
    void askScale();
    void applyScale();
    static stamp::MarkStyle savedStyle(Tool tool);
    static void saveStyle(Tool tool, const stamp::MarkStyle& style);

    QPointer<PageView> m_view;
    QActionGroup* m_group;
    QList<QAction*> m_tools;
    bool m_loading = false;
    Tool m_styleTool = Tool::Select; // 設定欄が表している道具

    ColorButton *m_color, *m_fill;
    QDoubleSpinBox *m_width, *m_fontSize, *m_opacity;
    QFontComboBox* m_font;
    QCheckBox* m_bold;
    WritingSwitch* m_writing;
    QPushButton* m_scale;
    QWidget* m_signs;
    QList<QToolButton*> m_signButtons;
    QCheckBox* m_fitSign;
    QWidget* m_panel;
    QFormLayout* m_rows;
    QLabel* m_hint;
};

} // namespace pagiseal::app
