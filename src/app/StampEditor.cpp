#include "app/StampEditor.h"

#include "app/ColorButton.h"
#include "app/StampLibrary.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QToolButton>

#include <algorithm>

namespace pagiseal::app {

using stamp::Border;
using stamp::Shape;
using stamp::StampTemplate;

class StampEditor::Preview : public QWidget {
public:
    Preview()
    {
        setMinimumSize(300, 300);
        setAccessibleName(StampEditor::tr("印鑑の見本"));
    }
    void show(const stamp::Drawing& drawing)
    {
        m_drawing = drawing;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), Qt::white);
        p.setPen(theme::colors().line);
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        if (m_drawing.size.isEmpty())
            return;
        const double k = std::min((width() - 40) / m_drawing.size.width(), (height() - 40) / m_drawing.size.height());
        p.translate((width() - m_drawing.size.width() * k) / 2, (height() - m_drawing.size.height() * k) / 2);
        p.scale(k, k);
        m_drawing.paint(p);
    }

private:
    stamp::Drawing m_drawing;
};

namespace {

QSlider* slider(int low, int high)
{
    auto* s = new QSlider(Qt::Horizontal);
    s->setRange(low, high);
    return s;
}

QDoubleSpinBox* spin(double low, double high, double step, const QString& suffix, int decimals = 1)
{
    auto* s = new QDoubleSpinBox;
    s->setRange(low, high);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    s->setSuffix(suffix);
    return s;
}

} // namespace

StampTemplate StampEditor::newText()
{
    StampTemplate s = stamp::stampFromText({}, Shape::Circle);
    s.rows = {{StampLibrary::profile().name.isEmpty() ? tr("名前") : StampLibrary::profile().name, 1}};
    return s;
}

StampEditor::StampEditor(const StampTemplate& given, const stamp::StampValues& values, QWidget* parent)
    : QDialog(parent), m_stamp(given), m_values(values), m_source(QImage::fromData(given.image))
{
    setWindowTitle(tr("印鑑を作る"));
    auto* outer = new QVBoxLayout(this);
    auto* columns = new QHBoxLayout;
    outer->addLayout(columns);
    m_preview = new Preview;
    m_form = new QFormLayout;
    columns->addLayout(m_form, 1);
    columns->addWidget(m_preview, 1);

    m_name = new QLineEdit;
    m_form->addRow(tr("一覧に出す名前"), m_name);
    m_shape = new QComboBox;
    const std::pair<QString, Shape> shapes[] = {{tr("丸印"), Shape::Circle},
                                                {tr("小判印"), Shape::Oval},
                                                {tr("角印"), Shape::Square},
                                                {tr("日付印（丸の中に 3 段）"), Shape::DateCircle},
                                                {tr("角丸の四角"), Shape::RoundRectangle},
                                                {tr("四角"), Shape::Rectangle},
                                                {tr("枠なし"), Shape::Plain},
                                                {tr("画像"), Shape::Image}};
    for (const auto& [text, shape] : shapes)
        m_shape->addItem(text, int(shape));
    m_form->addRow(tr("形"), m_shape);

    m_rows = new QTableWidget(0, 2);
    m_rows->setHorizontalHeaderLabels({tr("文字"), tr("大きさ（％）")});
    m_rows->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_rows->verticalHeader()->hide();
    m_rows->setFixedHeight(130);
    m_form->addRow(tr("文字"), m_rows);
    m_rowButtons = new QWidget;
    auto* buttons = new QHBoxLayout(m_rowButtons);
    buttons->setContentsMargins(0, 0, 0, 0);
    auto* insert = new QPushButton(tr("日付などを入れる"));
    auto* items = new QMenu(insert);
    const std::pair<QString, QString> itemList[] = {{tr("日付（2026.12.13）"), "{date:yyyy.MM.dd}"},
                                                    {tr("日付（26.12.13）"), "{date:yy.M.d}"},
                                                    {tr("日付（令和8年12月13日）"), QStringLiteral("{date:ggge年M月d日}")},
                                                    {tr("日付（R8.12.13）"), "{date:ge.M.d}"},
                                                    {tr("時刻（14:05）"), "{time:HH:mm}"},
                                                    {tr("氏名"), "{name}"},
                                                    {tr("部署"), "{department}"},
                                                    {tr("会社名"), "{company}"},
                                                    {tr("連番（0001）"), "{serial:4}"},
                                                    {tr("ファイル名"), "{filename}"}};
    for (const auto& [text, item] : itemList)
        items->addAction(text, this, [this, item = item] {
            const int row = std::max(0, m_rows->currentRow());
            if (m_rows->rowCount() == 0)
                addRow({}, 1);
            QTableWidgetItem* cell = m_rows->item(row, 0);
            cell->setText(cell->text() + item);
        });
    insert->setMenu(items);
    auto* add = new QPushButton(tr("行を足す"));
    auto* remove = new QPushButton(tr("行を消す"));
    connect(add, &QPushButton::clicked, this, [this] {
        addRow(tr("文字"), 1);
        readForm();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        m_rows->removeRow(m_rows->currentRow() < 0 ? m_rows->rowCount() - 1 : m_rows->currentRow());
        readForm();
    });
    buttons->addWidget(insert);
    buttons->addWidget(add);
    buttons->addWidget(remove);
    m_form->addRow(QString(), m_rowButtons);

    m_font = new QFontComboBox;
    m_font->setWritingSystem(QFontDatabase::Japanese);
    m_bold = new QCheckBox(tr("太字"));
    auto* fontRow = new QHBoxLayout;
    fontRow->addWidget(m_font, 1);
    fontRow->addWidget(m_bold);
    auto* fontBox = new QWidget;
    fontRow->setContentsMargins(0, 0, 0, 0);
    fontBox->setLayout(fontRow);
    m_form->addRow(tr("書体"), fontBox);

    m_writing = new WritingSwitch;
    m_form->addRow(tr("向き"), m_writing);

    m_width = spin(3, 300, 0.5, " mm");
    m_height = spin(3, 300, 0.5, " mm");
    m_size = new QWidget;
    auto* sizeRow = new QHBoxLayout(m_size);
    sizeRow->setContentsMargins(0, 0, 0, 0);
    sizeRow->addWidget(m_width);
    sizeRow->addWidget(new QLabel(QStringLiteral("×")));
    sizeRow->addWidget(m_height);
    sizeRow->addStretch(1);
    m_form->addRow(tr("幅 × 高さ"), m_size);

    m_color = new ColorButton(tr("印鑑の色"));
    m_form->addRow(tr("色"), m_color);
    m_opacity = slider(20, 100);
    m_form->addRow(tr("濃さ"), m_opacity);
    m_border = new QComboBox;
    m_border->addItems({tr("1 本線"), tr("2 本線"), tr("なし")});
    m_form->addRow(tr("枠"), m_border);
    m_borderWidth = spin(0.1, 5, 0.05, " mm", 2);
    m_form->addRow(tr("枠の太さ"), m_borderWidth);
    m_worn = slider(0, 100);
    m_form->addRow(tr("かすれ"), m_worn);

    m_chooseImage = new QToolButton;
    m_chooseImage->setText(tr("画像を選ぶ…"));
    connect(m_chooseImage, &QToolButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("印鑑の画像を選ぶ"), {},
                                                          tr("画像 (*.png *.jpg *.jpeg *.bmp *.webp *.svg *.tif *.tiff)"));
        if (!file.isEmpty() && !loadImage(file))
            QMessageBox::warning(this, windowTitle(), tr("この画像は読み込めません"));
    });
    m_form->addRow(tr("画像"), m_chooseImage);
    m_clear = new QCheckBox(tr("白い背景を透明にする"));
    m_form->addRow(QString(), m_clear);
    m_threshold = slider(10, 180);
    m_form->addRow(tr("背景を消す強さ"), m_threshold);
    m_trim = new QCheckBox(tr("まわりの余白を切り取る"));
    m_form->addRow(QString(), m_trim);
    m_recolor = new QCheckBox(tr("上の色に統一する"));
    m_form->addRow(QString(), m_recolor);
    m_angle = spin(-180, 180, 0.5, QStringLiteral("°"));
    m_form->addRow(tr("傾きを直す"), m_angle);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Save)->setText(tr("保存"));
    box->button(QDialogButtonBox::Cancel)->setText(tr("やめる"));
    outer->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        readForm();
        if (m_stamp.shape == Shape::Image && m_stamp.image.isEmpty()) {
            QMessageBox::information(this, windowTitle(), tr("先に画像を選んでください"));
            return;
        }
        if (m_stamp.name.isEmpty())
            m_stamp.name = m_stamp.shape == Shape::Image ? tr("画像の印鑑") : stamp::plainText(m_stamp, m_values);
        if (m_stamp.name.isEmpty()) {
            QMessageBox::information(this, windowTitle(), tr("印鑑の文字を入れてください"));
            return;
        }
        accept();
    });

    m_clear->setChecked(true);
    m_trim->setChecked(true);
    m_threshold->setValue(60);
    showStamp();

    connect(m_shape, &QComboBox::activated, this, &StampEditor::shapeChosen);
    const auto changed = [this] { readForm(); };
    connect(m_name, &QLineEdit::textEdited, this, changed);
    connect(m_rows, &QTableWidget::itemChanged, this, changed);
    connect(m_font, &QFontComboBox::currentFontChanged, this, changed);
    connect(m_bold, &QCheckBox::toggled, this, changed);
    connect(m_writing, &WritingSwitch::changed, this, [this](bool on) {
        if (on != (m_stamp.width < m_stamp.height)) { // 文字の並ぶ向きに合わせて、枠も縦長・横長にする
            m_loading = true;
            const double width = m_width->value();
            m_width->setValue(m_height->value());
            m_height->setValue(width);
            m_loading = false;
        }
        readForm();
    });
    connect(m_height, &QDoubleSpinBox::valueChanged, this, changed);
    connect(m_width, &QDoubleSpinBox::valueChanged, this, [this](double w) {
        // 丸と画像は、縦横の比を保つ
        if (!m_loading && (m_stamp.shape == Shape::Circle || m_stamp.shape == Shape::DateCircle || m_stamp.shape == Shape::Image)) {
            m_loading = true;
            m_height->setValue(m_stamp.width > 0 ? w * m_stamp.height / m_stamp.width : w);
            m_loading = false;
        }
        readForm();
    });
    connect(m_color, &ColorButton::colorChosen, this, [this] {
        readForm();
        rebuildImage();
    });
    connect(m_opacity, &QSlider::valueChanged, this, changed);
    connect(m_border, &QComboBox::activated, this, changed);
    connect(m_borderWidth, &QDoubleSpinBox::valueChanged, this, changed);
    connect(m_worn, &QSlider::valueChanged, this, changed);
    const auto imageChanged = [this] { rebuildImage(); };
    connect(m_clear, &QCheckBox::toggled, this, imageChanged);
    connect(m_trim, &QCheckBox::toggled, this, imageChanged);
    connect(m_recolor, &QCheckBox::toggled, this, imageChanged);
    connect(m_threshold, &QSlider::valueChanged, this, imageChanged);
    connect(m_angle, &QDoubleSpinBox::valueChanged, this, imageChanged);
}

void StampEditor::addRow(const QString& text, double scale)
{
    const QSignalBlocker block(m_rows);
    const int row = m_rows->rowCount();
    m_rows->insertRow(row);
    m_rows->setItem(row, 0, new QTableWidgetItem(text));
    m_rows->setItem(row, 1, new QTableWidgetItem(QString::number(std::lround(scale * 100))));
}

void StampEditor::showStamp()
{
    m_loading = true;
    m_name->setText(m_stamp.name);
    m_shape->setCurrentIndex(m_shape->findData(int(m_stamp.shape)));
    m_rows->setRowCount(0);
    for (const stamp::Row& r : m_stamp.rows)
        addRow(r.text, r.scale);
    m_font->setCurrentFont(QFont(m_stamp.font));
    m_bold->setChecked(m_stamp.bold);
    m_writing->setVertical(m_stamp.vertical);
    m_width->setValue(m_stamp.width);
    m_height->setValue(m_stamp.height);
    m_color->setColor(m_stamp.color);
    m_opacity->setValue(int(std::lround(m_stamp.opacity * 100)));
    m_border->setCurrentIndex(int(m_stamp.border));
    m_borderWidth->setValue(m_stamp.borderWidth);
    m_worn->setValue(int(std::lround(m_stamp.worn * 100)));
    m_loading = false;
    updateRows();
    m_preview->show(stamp::render(m_stamp, m_values));
}

// 形に関係のない項目を隠す
void StampEditor::updateRows()
{
    const bool image = m_stamp.shape == Shape::Image;
    const bool plain = m_stamp.shape == Shape::Plain;
    for (QWidget* w : {static_cast<QWidget*>(m_rows), m_rowButtons, m_font->parentWidget(), static_cast<QWidget*>(m_worn)})
        m_form->setRowVisible(w, !image);
    m_form->setRowVisible(m_writing, plain || m_stamp.shape == Shape::Rectangle || m_stamp.shape == Shape::RoundRectangle);
    for (QWidget* w : {static_cast<QWidget*>(m_border), static_cast<QWidget*>(m_borderWidth)})
        m_form->setRowVisible(w, !image && !plain);
    for (QWidget* w : {static_cast<QWidget*>(m_chooseImage), static_cast<QWidget*>(m_clear), static_cast<QWidget*>(m_threshold),
                       static_cast<QWidget*>(m_trim), static_cast<QWidget*>(m_recolor), static_cast<QWidget*>(m_angle)})
        m_form->setRowVisible(w, image);
}

void StampEditor::readForm()
{
    if (m_loading)
        return;
    m_stamp.name = m_name->text().trimmed();
    m_stamp.rows.clear();
    for (int i = 0; i < m_rows->rowCount(); ++i)
        m_stamp.rows.push_back({m_rows->item(i, 0) ? m_rows->item(i, 0)->text() : QString(),
                                std::clamp((m_rows->item(i, 1) ? m_rows->item(i, 1)->text().toDouble() : 100) / 100, 0.1, 10.0)});
    m_stamp.font = m_font->currentFont().family();
    m_stamp.bold = m_bold->isChecked();
    m_stamp.vertical = m_writing->isVertical();
    m_stamp.width = m_width->value();
    m_stamp.height = m_height->value();
    m_stamp.color = m_color->color();
    m_stamp.opacity = m_opacity->value() / 100.0;
    m_stamp.border = Border(m_border->currentIndex());
    m_stamp.borderWidth = m_borderWidth->value();
    m_stamp.worn = m_worn->value() / 100.0;
    m_preview->show(stamp::render(m_stamp, m_values));
}

// 形を変えたら、その形に合う大きさと書体にする。入れた文字と色は残す
void StampEditor::shapeChosen()
{
    const Shape shape = Shape(m_shape->currentData().toInt());
    if (shape == m_stamp.shape)
        return;
    readForm();
    QString text;
    for (const stamp::Row& r : m_stamp.rows)
        if (!r.text.contains(u'{'))
            text += r.text;
    StampTemplate next = stamp::stampFromText(text, shape);
    next.id = m_stamp.id;
    next.name = m_stamp.name;
    next.color = m_stamp.color;
    next.opacity = m_stamp.opacity;
    next.worn = m_stamp.worn;
    next.image = m_stamp.image;
    if (shape != Shape::DateCircle && m_stamp.rows.size() > 1)
        next.rows = m_stamp.rows;
    m_stamp = next;
    showStamp();
    if (shape == Shape::Image)
        rebuildImage();
}

bool StampEditor::loadImage(const QString& file)
{
    QImageReader reader(file);
    reader.setAutoTransform(true);
    if (reader.format() == "svg")
        reader.setScaledSize(reader.size().scaled(1200, 1200, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull())
        return false;
    m_source = image;
    m_stamp.shape = Shape::Image;
    if (m_stamp.name.isEmpty())
        m_stamp.name = QFileInfo(file).completeBaseName();
    m_stamp.opacity = 1;
    showStamp();
    rebuildImage();
    // 印鑑らしい大きさから始める
    m_width->setValue(m_stamp.width >= m_stamp.height ? 20 : 20 * m_stamp.width / m_stamp.height);
    return true;
}

void StampEditor::rebuildImage()
{
    if (m_stamp.shape != Shape::Image || m_source.isNull())
        return;
    const QImage image = stamp::prepareImage(
        m_source, {m_clear->isChecked(), m_trim->isChecked(), m_recolor->isChecked(), m_color->color(), m_angle->value(), m_threshold->value()});
    m_stamp.image.clear();
    QBuffer buffer(&m_stamp.image);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    m_stamp.height = std::clamp(m_stamp.width * image.height() / std::max(1, image.width()), 3.0, 300.0);
    m_loading = true;
    m_height->setValue(m_stamp.height);
    m_loading = false;
    readForm();
}

bool editProfile(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(StampEditor::tr("印鑑に入れる氏名など"));
    auto* form = new QFormLayout(&dialog);
    StampLibrary::Profile p = StampLibrary::profile();
    auto* name = new QLineEdit(p.name);
    auto* department = new QLineEdit(p.department);
    auto* company = new QLineEdit(p.company);
    auto* hint = new QLabel(theme::note(StampEditor::tr("確認印・承認印などに入ります。この PC の中だけに保存します")));
    hint->setWordWrap(true);
    form->addRow(hint);
    form->addRow(StampEditor::tr("氏名"), name);
    form->addRow(StampEditor::tr("部署"), department);
    form->addRow(StampEditor::tr("会社名"), company);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setText(StampEditor::tr("決定"));
    box->button(QDialogButtonBox::Cancel)->setText(StampEditor::tr("やめる"));
    form->addRow(box);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    StampLibrary::setProfile({name->text().trimmed(), department->text().trimmed(), company->text().trimmed()});
    return true;
}

} // namespace pagiseal::app
