#pragma once

#include "core/stamp/StampTemplate.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QFormLayout;
class QLineEdit;
class QSlider;
class QSpinBox;
class QTableWidget;
class QToolButton;

namespace pagiseal::app {


class ColorButton;
class WritingSwitch;

// 印鑑を作る・直す画面
class StampEditor : public QDialog {
    Q_OBJECT
public:
    StampEditor(const stamp::StampTemplate& stamp, const stamp::StampValues& values, QWidget* parent = nullptr);
    const stamp::StampTemplate& stamp() const { return m_stamp; }
    // 画像のファイルから始める。読めなければ false
    bool loadImage(const QString& file);

    static stamp::StampTemplate newText();

private:
    class Preview;
    void showStamp();
    void readForm();
    void shapeChosen();
    void addRow(const QString& text, double scale);
    void rebuildImage();
    void updateRows();

    stamp::StampTemplate m_stamp;
    const stamp::StampValues m_values;
    QImage m_source;
    bool m_loading = false;

    Preview* m_preview;
    QFormLayout* m_form;
    QLineEdit* m_name;
    QComboBox* m_shape;
    QTableWidget* m_rows;
    QWidget* m_rowButtons;
    QFontComboBox* m_font;
    QCheckBox* m_bold;
    WritingSwitch* m_writing;
    QWidget* m_size;
    QDoubleSpinBox *m_width, *m_height;
    ColorButton* m_color;
    QSlider* m_opacity;
    QComboBox* m_border;
    QDoubleSpinBox* m_borderWidth;
    QSlider* m_worn;
    QToolButton* m_chooseImage;
    QCheckBox *m_clear, *m_trim, *m_recolor;
    QSlider* m_threshold;
    QDoubleSpinBox* m_angle;
};

// 氏名・部署・会社名を入れる画面。やめたときは false
bool editProfile(QWidget* parent);

} // namespace pagiseal::app
