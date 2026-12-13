#include "app/PageDialogs.h"

#include "app/ColorButton.h"
#include "app/PageRange.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"
#include "core/stamp/DateText.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

namespace {

class PageDialogs {
    Q_DECLARE_TR_FUNCTIONS(PageDialogs)
};

constexpr double kMm = stamp::kPointsPerMm;

// 紙面の小さな見本に、これから描くものを重ねて見せる
class Preview : public QWidget {
public:
    explicit Preview(const PageSample& sample) : m_sample(sample)
    {
        setMinimumSize(300, 360);
        setAccessibleName(PageDialogs::tr("見本"));
    }
    std::function<void(QPainter&)> overlay; // ページの座標（pt）で描く
    bool behind = false;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), theme::colors().canvas);
        const double k = std::min((width() - 20.0) / m_sample.size.width, (height() - 20.0) / m_sample.size.height);
        p.translate((width() - m_sample.size.width * k) / 2, (height() - m_sample.size.height * k) / 2);
        p.scale(k, k);
        const QRectF page(0, 0, m_sample.size.width, m_sample.size.height);
        p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        p.fillRect(page, Qt::white);
        if (behind && overlay)
            overlay(p);
        if (!m_sample.image.isNull()) {
            p.save();
            p.setCompositionMode(QPainter::CompositionMode_Multiply);
            p.drawImage(page, m_sample.image);
            p.restore();
        }
        if (!behind && overlay)
            overlay(p);
    }

private:
    const PageSample& m_sample;
};

void paintSpec(QPainter& p, const stamp::MarkSpec& spec)
{
    const stamp::Drawing d = spec.drawing();
    p.save();
    p.translate(spec.center);
    p.rotate(spec.angle);
    p.translate(-d.size.width() / 2, -d.size.height() / 2);
    d.paint(p);
    p.restore();
}

struct Form {
    QDialog dialog;
    QFormLayout* rows;
    Preview* preview = nullptr;
    QLineEdit* pages = nullptr;
    std::vector<int> chosen;

    Form(QWidget* parent, const QString& title, const QString& ok, const PageSample* sample) : dialog(parent)
    {
        dialog.setWindowTitle(title);
        auto* outer = new QVBoxLayout(&dialog);
        auto* columns = new QHBoxLayout;
        outer->addLayout(columns, 1);
        rows = new QFormLayout;
        columns->addLayout(rows, 1);
        if (sample) {
            preview = new Preview(*sample);
            columns->addWidget(preview, 1);
        }
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        box->button(QDialogButtonBox::Ok)->setText(ok);
        box->button(QDialogButtonBox::Cancel)->setText(PageDialogs::tr("やめる"));
        outer->addWidget(box);
        const int count = sample ? sample->count : 0;
        QObject::connect(box, &QDialogButtonBox::accepted, &dialog, [this, count, title] {
            if (pages) {
                const auto parsed = parsePages(pages->text(), count);
                if (!parsed) {
                    QMessageBox::information(&dialog, title, PageDialogs::tr("対象のページを読み取れません。例：1-3, 5, 8-"));
                    return;
                }
                chosen = *parsed;
            }
            if (!check || check())
                dialog.accept();
        });
        QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    }
    std::function<bool()> check;

    void addPages(const PageSample& sample)
    {
        pages = new QLineEdit(sample.initialPages);
        pages->setToolTip(PageDialogs::tr("例：1-3, 5, 8-（全 %1 ページ）").arg(sample.count));
        rows->addRow(PageDialogs::tr("対象のページ"), pages);
    }
    bool run() { return dialog.exec() == QDialog::Accepted; }
};

QDoubleSpinBox* spin(double low, double high, double value, double step, const QString& suffix, int decimals = 1)
{
    auto* s = new QDoubleSpinBox;
    s->setRange(low, high);
    s->setDecimals(decimals);
    s->setSingleStep(step);
    s->setSuffix(suffix);
    s->setValue(value);
    return s;
}

QFontComboBox* fontBox(const QString& family)
{
    auto* f = new QFontComboBox;
    f->setWritingSystem(QFontDatabase::Japanese);
    f->setCurrentFont(QFont(family));
    return f;
}

} // namespace

std::optional<Overlay> askPageNumbers(QWidget* parent, const PageSample& sample)
{
    Form form(parent, PageDialogs::tr("ページ番号・日付を入れる"), PageDialogs::tr("入れる"), &sample);
    auto* text = new QComboBox;
    text->setEditable(true);
    text->addItems({"{page}", "{page} / {pages}", "- {page} -", PageDialogs::tr("{page} ページ"), "{date:yyyy/MM/dd}",
                    PageDialogs::tr("{date:ggge年M月d日}"), "{filename}"});
    text->setToolTip(PageDialogs::tr("{page} 番号、{pages} 全体の数、{page:4} 桁をそろえた番号、{date:yyyy/MM/dd} 日付、{filename} ファイル名"));
    auto* place = new QComboBox;
    place->addItems({PageDialogs::tr("上・左"), PageDialogs::tr("上・中央"), PageDialogs::tr("上・右"), PageDialogs::tr("下・左"),
                     PageDialogs::tr("下・中央"), PageDialogs::tr("下・右")});
    place->setCurrentIndex(4);
    auto* start = new QSpinBox;
    start->setRange(-9999, 999999);
    start->setValue(1);
    auto* font = fontBox("BIZ UDGothic");
    auto* size = spin(4, 100, 10, 1, " pt");
    auto* margin = spin(0, 100, 10, 1, " mm");
    auto* color = new ColorButton(PageDialogs::tr("色"));
    color->setColor(QColor(0x111111));
    auto* writing = new WritingSwitch;
    form.rows->addRow(PageDialogs::tr("入れる文字"), text);
    form.rows->addRow(PageDialogs::tr("位置"), place);
    form.rows->addRow(PageDialogs::tr("端からの距離"), margin);
    form.rows->addRow(PageDialogs::tr("最初の番号"), start);
    form.rows->addRow(PageDialogs::tr("向き"), writing);
    form.rows->addRow(PageDialogs::tr("書体"), font);
    form.rows->addRow(PageDialogs::tr("大きさ"), size);
    form.rows->addRow(PageDialogs::tr("色"), color);
    form.addPages(sample);

    const auto maker = [&] {
        stamp::MarkStyle style;
        style.color = color->color();
        style.font = font->currentFont().family();
        style.fontSize = size->value();
        style.vertical = writing->isVertical();
        const std::vector<int> pages = parsePages(form.pages->text(), sample.count).value_or(std::vector<int>());
        return [=, name = sample.fileName, pattern = text->currentText(), at = place->currentIndex(), edge = margin->value() * kMm,
                first = start->value(), when = QDateTime::currentDateTime()](int page, pdf::PageSize sheet) -> std::optional<stamp::MarkSpec> {
            const auto found = std::find(pages.begin(), pages.end(), page);
            if (found == pages.end())
                return std::nullopt;
            const int number = first + int(found - pages.begin());
            QString t = pattern;
            for (int digits = 1; digits <= 8; ++digits)
                t.replace(QStringLiteral("{page:%1}").arg(digits), QStringLiteral("%1").arg(number, digits, 10, QChar(u'0')));
            t.replace("{page}", QString::number(number));
            t.replace("{pages}", QString::number(first + int(pages.size()) - 1));
            stamp::StampValues values;
            values.when = when;
            values.fileName = name;
            stamp::MarkSpec spec;
            spec.type = pdf::MarkType::Text;
            spec.text = stamp::expand(t, values);
            if (spec.text.trimmed().isEmpty())
                return std::nullopt;
            spec.style = style;
            spec.size = spec.drawing().size;
            const double w = spec.size.width(), h = spec.size.height();
            const int column = at % 3;
            spec.center = {column == 0 ? edge + w / 2 : column == 1 ? sheet.width / 2 : sheet.width - edge - w / 2,
                           at < 3 ? edge + h / 2 : sheet.height - edge - h / 2};
            return spec;
        };
    };
    form.preview->overlay = [&](QPainter& p) {
        if (const auto spec = maker()(sample.page, sample.size))
            paintSpec(p, *spec);
    };
    const auto refresh = [&] { form.preview->update(); };
    QObject::connect(text, &QComboBox::editTextChanged, &form.dialog, refresh);
    QObject::connect(place, &QComboBox::currentIndexChanged, &form.dialog, refresh);
    QObject::connect(start, &QSpinBox::valueChanged, &form.dialog, refresh);
    QObject::connect(font, &QFontComboBox::currentFontChanged, &form.dialog, refresh);
    QObject::connect(size, &QDoubleSpinBox::valueChanged, &form.dialog, refresh);
    QObject::connect(margin, &QDoubleSpinBox::valueChanged, &form.dialog, refresh);
    QObject::connect(color, &ColorButton::colorChosen, &form.dialog, refresh);
    QObject::connect(writing, &WritingSwitch::changed, &form.dialog, refresh);
    QObject::connect(form.pages, &QLineEdit::textChanged, &form.dialog, refresh);
    if (!form.run())
        return std::nullopt;
    return Overlay{form.chosen, false, maker()};
}

std::optional<Overlay> askWatermark(QWidget* parent, const PageSample& sample)
{
    Form form(parent, PageDialogs::tr("透かしを入れる"), PageDialogs::tr("入れる"), &sample);
    auto* text = new QComboBox;
    text->setEditable(true);
    text->addItems({PageDialogs::tr("社外秘"), PageDialogs::tr("下書き"), PageDialogs::tr("見本"), PageDialogs::tr("複写禁止"), "CONFIDENTIAL", "DRAFT"});
    auto* picture = new QPushButton(PageDialogs::tr("画像を使う…"));
    auto* font = fontBox("BIZ UDGothic");
    auto* size = spin(8, 400, 90, 5, " pt", 0);
    auto* angle = spin(-180, 180, -45, 5, QStringLiteral("°"), 0);
    auto* color = new ColorButton(PageDialogs::tr("色"));
    color->setColor(QColor(0xD2301F));
    auto* writing = new WritingSwitch;
    auto* strength = new QSlider(Qt::Horizontal);
    strength->setRange(5, 100);
    strength->setValue(18);
    auto* behind = new QCheckBox(PageDialogs::tr("本文の下に入れる"));
    behind->setToolTip(PageDialogs::tr("スキャンした書類など、紙面全体が画像の PDF では見えなくなります"));
    form.rows->addRow(PageDialogs::tr("入れる文字"), text);
    form.rows->addRow(QString(), picture);
    form.rows->addRow(PageDialogs::tr("向き"), writing);
    form.rows->addRow(PageDialogs::tr("書体"), font);
    form.rows->addRow(PageDialogs::tr("大きさ"), size);
    form.rows->addRow(PageDialogs::tr("角度"), angle);
    form.rows->addRow(PageDialogs::tr("色"), color);
    form.rows->addRow(PageDialogs::tr("濃さ"), strength);
    form.rows->addRow(QString(), behind);
    form.addPages(sample);
    QByteArray image;

    const auto maker = [&] {
        stamp::MarkSpec spec;
        spec.angle = std::fmod(angle->value() + 360, 360);
        if (image.isEmpty()) {
            spec.type = pdf::MarkType::Text;
            spec.text = text->currentText();
            spec.style.color = color->color();
            spec.style.font = font->currentFont().family();
            spec.style.fontSize = size->value();
            spec.style.vertical = writing->isVertical();
            spec.style.bold = true;
            spec.style.opacity = strength->value() / 100.0;
        } else {
            spec.type = pdf::MarkType::Stamp;
            spec.stamp.shape = stamp::Shape::Image;
            spec.stamp.image = image;
            spec.stamp.opacity = strength->value() / 100.0;
            const QSizeF pixels = QImage::fromData(image).size();
            // 画像は、文字の大きさの 4 倍の幅にする
            spec.size = {size->value() * 4, size->value() * 4 * pixels.height() / std::max(1.0, pixels.width())};
        }
        if (spec.size.isEmpty())
            spec.size = spec.drawing().size;
        return [spec, pages = parsePages(form.pages->text(), sample.count).value_or(std::vector<int>())](int page, pdf::PageSize sheet) mutable
                   -> std::optional<stamp::MarkSpec> {
            if (std::find(pages.begin(), pages.end(), page) == pages.end() || (spec.type == pdf::MarkType::Text && spec.text.trimmed().isEmpty()))
                return std::nullopt;
            stamp::MarkSpec s = spec;
            s.center = {sheet.width / 2, sheet.height / 2};
            return s;
        };
    };
    form.preview->overlay = [&](QPainter& p) {
        if (auto spec = maker()(sample.page, sample.size))
            paintSpec(p, *spec);
    };
    const auto refresh = [&] {
        form.preview->behind = behind->isChecked();
        form.preview->update();
    };
    QObject::connect(picture, &QPushButton::clicked, &form.dialog, [&] {
        const QString file = QFileDialog::getOpenFileName(&form.dialog, PageDialogs::tr("透かしの画像を選ぶ"), {}, PageDialogs::tr("画像 (*.png *.jpg *.jpeg)"));
        QFile f(file);
        if (file.isEmpty() || !f.open(QIODevice::ReadOnly))
            return;
        const QByteArray data = f.readAll();
        if (QImage::fromData(data).isNull()) {
            QMessageBox::warning(&form.dialog, form.dialog.windowTitle(), PageDialogs::tr("この画像は読み込めません"));
            return;
        }
        image = data;
        text->setEnabled(false);
        font->setEnabled(false);
        color->setEnabled(false);
        writing->setEnabled(false);
        refresh();
    });
    QObject::connect(text, &QComboBox::editTextChanged, &form.dialog, refresh);
    QObject::connect(font, &QFontComboBox::currentFontChanged, &form.dialog, refresh);
    QObject::connect(size, &QDoubleSpinBox::valueChanged, &form.dialog, refresh);
    QObject::connect(angle, &QDoubleSpinBox::valueChanged, &form.dialog, refresh);
    QObject::connect(color, &ColorButton::colorChosen, &form.dialog, refresh);
    QObject::connect(writing, &WritingSwitch::changed, &form.dialog, refresh);
    QObject::connect(strength, &QSlider::valueChanged, &form.dialog, refresh);
    QObject::connect(behind, &QCheckBox::toggled, &form.dialog, refresh);
    QObject::connect(form.pages, &QLineEdit::textChanged, &form.dialog, refresh);
    if (!form.run())
        return std::nullopt;
    return Overlay{form.chosen, behind->isChecked(), maker()};
}

std::optional<Overlay> askBackground(QWidget* parent, const PageSample& sample)
{
    Form form(parent, PageDialogs::tr("背景を付ける"), PageDialogs::tr("付ける"), &sample);
    form.preview->behind = true;
    auto* color = new ColorButton(PageDialogs::tr("色"));
    color->setColor(QColor(0xFFF8E1));
    auto* picture = new QPushButton(PageDialogs::tr("画像を使う…"));
    auto* strength = new QSlider(Qt::Horizontal);
    strength->setRange(5, 100);
    strength->setValue(100);
    form.rows->addRow(PageDialogs::tr("色"), color);
    form.rows->addRow(QString(), picture);
    form.rows->addRow(PageDialogs::tr("濃さ"), strength);
    form.addPages(sample);
    auto* hint = new QLabel;
    hint->setMinimumWidth(360);
    theme::setNote(hint, PageDialogs::tr("スキャンした書類など、紙面全体が画像の PDF では見えません"));
    form.rows->addRow(hint);
    QByteArray image;
    QSizeF pixels;
    const auto maker = [&] {
        stamp::MarkSpec spec;
        if (image.isEmpty()) {
            spec.type = pdf::MarkType::Rectangle;
            spec.style.fill = color->color();
            spec.style.lineWidth = 0;
            spec.style.opacity = strength->value() / 100.0;
        } else {
            spec.type = pdf::MarkType::Stamp;
            spec.stamp.shape = stamp::Shape::Image;
            spec.stamp.image = image;
            spec.stamp.opacity = strength->value() / 100.0;
        }
        return [spec, pixels, pages = parsePages(form.pages->text(), sample.count).value_or(std::vector<int>())](int page, pdf::PageSize sheet) mutable
                   -> std::optional<stamp::MarkSpec> {
            if (std::find(pages.begin(), pages.end(), page) == pages.end())
                return std::nullopt;
            stamp::MarkSpec s = spec;
            s.center = {sheet.width / 2, sheet.height / 2};
            const QSizeF whole(sheet.width, sheet.height);
            s.size = pixels.isEmpty() ? whole : pixels.scaled(whole, Qt::KeepAspectRatioByExpanding); // 画像は、紙面を覆う大きさにする
            return s;
        };
    };
    form.preview->overlay = [&](QPainter& p) {
        p.save();
        p.setClipRect(QRectF(0, 0, sample.size.width, sample.size.height));
        if (auto spec = maker()(sample.page, sample.size))
            paintSpec(p, *spec);
        p.restore();
    };
    const auto refresh = [&] { form.preview->update(); };
    QObject::connect(picture, &QPushButton::clicked, &form.dialog, [&] {
        const QString file = QFileDialog::getOpenFileName(&form.dialog, PageDialogs::tr("背景の画像を選ぶ"), {}, PageDialogs::tr("画像 (*.png *.jpg *.jpeg)"));
        QFile f(file);
        if (file.isEmpty() || !f.open(QIODevice::ReadOnly))
            return;
        const QByteArray data = f.readAll();
        const QImage loaded = QImage::fromData(data);
        if (loaded.isNull()) {
            QMessageBox::warning(&form.dialog, form.dialog.windowTitle(), PageDialogs::tr("この画像は読み込めません"));
            return;
        }
        image = data;
        pixels = loaded.size();
        color->setEnabled(false);
        refresh();
    });
    QObject::connect(color, &ColorButton::colorChosen, &form.dialog, refresh);
    QObject::connect(strength, &QSlider::valueChanged, &form.dialog, refresh);
    QObject::connect(form.pages, &QLineEdit::textChanged, &form.dialog, refresh);
    if (!form.run())
        return std::nullopt;
    return Overlay{form.chosen, true, maker()};
}

std::optional<Crop> askCrop(QWidget* parent, const PageSample& sample)
{
    Form form(parent, PageDialogs::tr("余白を切り取る"), PageDialogs::tr("切り取る"), &sample);
    auto* hint = new QLabel;
    hint->setMinimumWidth(360);
    theme::setNote(hint, PageDialogs::tr("見える範囲を狭めます。切り取った部分の内容はファイルに残ります。"
                                            "内容を消したいときは「墨消し」を使ってください"));
    form.rows->addRow(hint);
    const double wide = sample.size.width / kMm, tall = sample.size.height / kMm;
    auto* left = spin(0, wide, 0, 1, " mm");
    auto* right = spin(0, wide, 0, 1, " mm");
    auto* top = spin(0, tall, 0, 1, " mm");
    auto* bottom = spin(0, tall, 0, 1, " mm");
    form.rows->addRow(PageDialogs::tr("上"), top);
    form.rows->addRow(PageDialogs::tr("下"), bottom);
    form.rows->addRow(PageDialogs::tr("左"), left);
    form.rows->addRow(PageDialogs::tr("右"), right);
    auto* automatic = new QPushButton(PageDialogs::tr("余白を自動で測る"));
    form.rows->addRow(QString(), automatic);
    form.addPages(sample);
    QObject::connect(automatic, &QPushButton::clicked, &form.dialog, [&] {
        const QImage image = sample.image.convertToFormat(QImage::Format_Grayscale8);
        QRect ink;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (image.constScanLine(y)[x] < 235)
                    ink |= QRect(x, y, 1, 1);
        if (ink.isEmpty())
            return;
        const double k = wide / image.width(), keep = 3; // 3 mm 残す
        left->setValue(std::max(0.0, ink.left() * k - keep));
        right->setValue(std::max(0.0, (image.width() - 1 - ink.right()) * k - keep));
        top->setValue(std::max(0.0, ink.top() * k - keep));
        bottom->setValue(std::max(0.0, (image.height() - 1 - ink.bottom()) * k - keep));
    });
    automatic->setEnabled(!sample.image.isNull());
    form.preview->overlay = [&](QPainter& p) {
        const QRectF page(0, 0, sample.size.width, sample.size.height);
        const QRectF kept = page.adjusted(left->value() * kMm, top->value() * kMm, -right->value() * kMm, -bottom->value() * kMm);
        QPainterPath outside;
        outside.addRect(page);
        outside.addRect(kept);
        p.fillPath(outside, QColor(20, 30, 60, 110));
        p.setPen(QPen(theme::light().seal, 2));
        p.drawRect(kept);
    };
    for (QDoubleSpinBox* s : {left, right, top, bottom})
        QObject::connect(s, &QDoubleSpinBox::valueChanged, &form.dialog, [&] { form.preview->update(); });
    form.check = [&] {
        if (left->value() + right->value() > wide - 5 || top->value() + bottom->value() > tall - 5) {
            QMessageBox::information(&form.dialog, form.dialog.windowTitle(), PageDialogs::tr("切り取る幅が大きすぎます"));
            return false;
        }
        return left->value() + right->value() + top->value() + bottom->value() > 0;
    };
    if (!form.run())
        return std::nullopt;
    return Crop{form.chosen,
                {float(left->value() * kMm), float(top->value() * kMm), float(right->value() * kMm), float(bottom->value() * kMm)}};
}

std::optional<Split> askSplit(QWidget* parent, const PageSample& sample, const std::vector<pdf::OutlineItem>& outline, const QString& folder)
{
    Form form(parent, PageDialogs::tr("分割"), PageDialogs::tr("分割する"), nullptr);
    auto* every = new QRadioButton(PageDialogs::tr("同じページ数ずつ"));
    auto* number = new QSpinBox;
    number->setRange(1, std::max(1, sample.count - 1));
    number->setSuffix(PageDialogs::tr(" ページ"));
    auto* ranges = new QRadioButton(PageDialogs::tr("範囲を指定（「/」で区切る）"));
    auto* text = new QLineEdit;
    text->setPlaceholderText(PageDialogs::tr("例：1-3 / 4-8 / 9-"));
    auto* marks = new QRadioButton(PageDialogs::tr("いちばん上の段のしおりごと"));
    std::vector<int> starts;
    for (const pdf::OutlineItem& item : outline)
        if (item.level == 0 && item.page >= 0)
            starts.push_back(item.page);
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    marks->setEnabled(starts.size() > 1);
    every->setChecked(true);
    auto* base = new QLineEdit(sample.fileName);
    auto* place = new QLineEdit(QDir::toNativeSeparators(folder));
    place->setReadOnly(true);
    auto* browse = new QPushButton(PageDialogs::tr("変更…"));
    QObject::connect(browse, &QPushButton::clicked, &form.dialog, [&] {
        const QString f = QFileDialog::getExistingDirectory(&form.dialog, PageDialogs::tr("保存するフォルダ"), place->text());
        if (!f.isEmpty())
            place->setText(QDir::toNativeSeparators(f));
    });
    QObject::connect(text, &QLineEdit::textEdited, ranges, [ranges] { ranges->setChecked(true); });
    form.rows->addRow(every, number);
    form.rows->addRow(ranges, text);
    form.rows->addRow(marks);
    form.rows->addRow(PageDialogs::tr("ファイル名の始まり"), base);
    form.rows->addRow(PageDialogs::tr("保存するフォルダ"), place);
    form.rows->addRow(QString(), browse);

    Split split;
    form.check = [&] {
        split.parts.clear();
        if (every->isChecked()) {
            for (int i = 0; i < sample.count; i += number->value()) {
                auto& part = split.parts.emplace_back();
                for (int p = i; p < std::min(sample.count, i + number->value()); ++p)
                    part.push_back(p);
            }
        } else if (marks->isChecked()) {
            if (starts.front() != 0)
                starts.insert(starts.begin(), 0);
            for (size_t i = 0; i < starts.size(); ++i) {
                auto& part = split.parts.emplace_back();
                for (int p = starts[i]; p < (i + 1 < starts.size() ? starts[i + 1] : sample.count); ++p)
                    part.push_back(p);
            }
        } else {
            for (const QString& piece : text->text().normalized(QString::NormalizationForm_KC).split(u'/')) {
                const auto pages = parsePages(piece, sample.count);
                if (!pages) {
                    QMessageBox::information(&form.dialog, form.dialog.windowTitle(), PageDialogs::tr("範囲を読み取れません：%1").arg(piece));
                    return false;
                }
                split.parts.push_back(*pages);
            }
        }
        split.folder = QDir::fromNativeSeparators(place->text());
        split.baseName = base->text().trimmed();
        for (const QChar c : QStringLiteral("/\\:*?\"<>|"))
            split.baseName.replace(c, u'_');
        if (split.baseName.isEmpty())
            split.baseName = PageDialogs::tr("分割");
        return true;
    };
    if (!form.run())
        return std::nullopt;
    return split;
}

std::optional<pdf::SaveOptions> askProtection(QWidget* parent)
{
    Form form(parent, PageDialogs::tr("パスワードを付けて保存"), PageDialogs::tr("次へ"), nullptr);
    const auto secret = [] {
        auto* e = new QLineEdit;
        e->setEchoMode(QLineEdit::Password);
        return e;
    };
    auto *open = secret(), *openAgain = secret(), *owner = secret(), *ownerAgain = secret();
    auto* print = new QCheckBox(PageDialogs::tr("印刷を許可する"));
    auto* copy = new QCheckBox(PageDialogs::tr("文字や画像のコピーを許可する"));
    auto* edit = new QCheckBox(PageDialogs::tr("内容の変更とページの整理を許可する"));
    auto* marks = new QCheckBox(PageDialogs::tr("注釈とフォームの入力を許可する"));
    for (QCheckBox* c : {print, copy, edit, marks})
        c->setChecked(true);
    auto* hint = new QLabel;
    hint->setMinimumWidth(360);
    theme::setNote(hint, PageDialogs::tr("忘れると開けなくなります。パスワードは PagiSeal には保存されません。"
                                            "許可の設定は、対応しているアプリでだけ守られます"));
    form.rows->addRow(PageDialogs::tr("開くときのパスワード"), open);
    form.rows->addRow(PageDialogs::tr("もう一度"), openAgain);
    form.rows->addRow(PageDialogs::tr("制限を外すためのパスワード"), owner);
    form.rows->addRow(PageDialogs::tr("もう一度"), ownerAgain);
    for (QCheckBox* c : {print, copy, edit, marks})
        form.rows->addRow(QString(), c);
    form.rows->addRow(hint);
    pdf::SaveOptions options;
    options.security = pdf::SaveOptions::Security::Protect;
    form.check = [&] {
        const auto say = [&](const QString& message) {
            QMessageBox::information(&form.dialog, form.dialog.windowTitle(), message);
            return false;
        };
        const bool limited = !print->isChecked() || !copy->isChecked() || !edit->isChecked() || !marks->isChecked();
        if (open->text() != openAgain->text() || owner->text() != ownerAgain->text())
            return say(PageDialogs::tr("2 回入力したパスワードが違います"));
        if (open->text().isEmpty() && owner->text().isEmpty())
            return say(PageDialogs::tr("パスワードを入力してください"));
        if (limited && owner->text().isEmpty())
            return say(PageDialogs::tr("印刷やコピーを制限するには、制限を外すためのパスワードも必要です"));
        if (limited && owner->text() == open->text())
            return say(PageDialogs::tr("制限を外すためのパスワードは、開くときのパスワードと違うものにしてください"));
        // 規格の上限（UTF-8 で 127 バイト）を超えると、開けないファイルになる
        if (open->text().toUtf8().size() > 127 || owner->text().toUtf8().size() > 127)
            return say(PageDialogs::tr("パスワードが長すぎます"));
        return true;
    };
    if (!form.run())
        return std::nullopt;
    options.userPassword = open->text().toStdString();
    options.ownerPassword = owner->text().isEmpty() ? options.userPassword : owner->text().toStdString();
    options.allowPrint = print->isChecked();
    options.allowCopy = copy->isChecked();
    options.allowEdit = edit->isChecked();
    options.allowMarks = marks->isChecked();
    return options;
}

std::optional<pdf::SaveOptions> askCompression(QWidget* parent)
{
    Form form(parent, PageDialogs::tr("サイズを小さくして保存"), PageDialogs::tr("次へ"), nullptr);
    auto* level = new QComboBox;
    level->addItems({PageDialogs::tr("ふつう（画面で読む・メールで送る）"), PageDialogs::tr("きれい（印刷にも使う）"),
                     PageDialogs::tr("高圧縮（とにかく小さく）"), PageDialogs::tr("画像は変えない")});
    auto* web = new QCheckBox(PageDialogs::tr("Web ページに載せる形にする（Web 最適化）"));
    web->setToolTip(PageDialogs::tr("大きな PDF でも、最初のページから順に表示されるようになります"));
    auto* hint = new QLabel;
    hint->setWordWrap(true);
    hint->setMinimumWidth(420);
    static const char* const kHints[] = {"画像の細かさを 150 dpi にします。画面で読むには十分です。", "画像の細かさを 220 dpi にします。印刷してもきれいです。",
                                         "画像の細かさを 96 dpi にし、写真や図を強く圧縮します。細かいところは少しぼやけます。", "使っていない部品を除き、同じものを 1 つにまとめるだけです。見た目は変わりません。"};
    const auto explain = [&] { theme::setNote(hint, PageDialogs::tr(kHints[level->currentIndex()]) + PageDialogs::tr("\n元のファイルは変わりません。")); };
    QObject::connect(level, &QComboBox::currentIndexChanged, &form.dialog, explain);
    explain();
    form.rows->addRow(PageDialogs::tr("小さくする強さ"), level);
    form.rows->addRow(hint);
    form.rows->addRow(web);
    if (!form.run())
        return std::nullopt;
    static constexpr int kDpi[] = {150, 220, 96, 0}, kQuality[] = {70, 82, 45, 0};
    pdf::SaveOptions options;
    options.imageDpi = kDpi[level->currentIndex()];
    options.imageQuality = kQuality[level->currentIndex()];
    options.strong = level->currentIndex() == 2;
    options.web = web->isChecked();
    options.subsetFonts = true;
    return options;
}

std::optional<pdf::Properties> askProperties(QWidget* parent, const pdf::Properties& current)
{
    Form form(parent, PageDialogs::tr("文書の情報"), PageDialogs::tr("決定"), nullptr);
    pdf::Properties p = current;
    const std::pair<QString, std::string*> fields[] = {{PageDialogs::tr("題名"), &p.title},
                                                       {PageDialogs::tr("作成者"), &p.author},
                                                       {PageDialogs::tr("内容"), &p.subject},
                                                       {PageDialogs::tr("キーワード"), &p.keywords}};
    std::vector<std::pair<QLineEdit*, std::string*>> edits;
    for (const auto& [label, value] : fields) {
        auto* e = new QLineEdit(QString::fromStdString(*value));
        e->setMinimumWidth(320);
        form.rows->addRow(label, e);
        edits.emplace_back(e, value);
    }
    const auto date = [](const std::string& s) {
        // D:20261213183000+09'00'
        const QDateTime d = QDateTime::fromString(QString::fromStdString(s).mid(2, 14), "yyyyMMddHHmmss");
        return d.isValid() ? d.toString("yyyy/MM/dd HH:mm") : QString::fromStdString(s);
    };
    for (const auto& [label, value] : {std::pair{PageDialogs::tr("作ったアプリ"), QString::fromStdString(p.creator)},
                                       {PageDialogs::tr("PDF にしたアプリ"), QString::fromStdString(p.producer)},
                                       {PageDialogs::tr("作成日時"), date(p.created)},
                                       {PageDialogs::tr("更新日時"), date(p.modified)},
                                       {PageDialogs::tr("PDF の版"), QString::fromStdString(p.version)}}) {
        auto* l = new QLabel(value);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form.rows->addRow(label, l);
    }
    if (!form.run())
        return std::nullopt;
    for (const auto& [e, value] : edits)
        *value = e->text().trimmed().toStdString();
    return p;
}

} // namespace pagiseal::app
