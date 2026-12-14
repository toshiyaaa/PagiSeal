#include "app/FormTools.h"

#include "app/ColorButton.h"
#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/PageView.h"
#include "app/TextFormatBar.h"
#include "core/pdf/Pages.h"
#include "core/stamp/FieldLook.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStringDecoder>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <set>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace pagiseal::app {

using pdf::Field;
using pdf::FieldType;

namespace {

class FormTools {
    Q_DECLARE_TR_FUNCTIONS(FormTools)
};

QString typeName(FieldType type)
{
    switch (type) {
    case FieldType::Text: return FormTools::tr("文字の欄");
    case FieldType::Check: return FormTools::tr("チェック");
    case FieldType::Radio: return FormTools::tr("丸の選択");
    case FieldType::Combo: return FormTools::tr("選択肢");
    case FieldType::List: return FormTools::tr("一覧");
    case FieldType::Button: return FormTools::tr("ボタン");
    case FieldType::Signature: return FormTools::tr("署名欄");
    }
    return {};
}

// 値の書式。PDF のフォームで広く使われている関数で書く
struct Format {
    QString name, script;
};
std::vector<Format> formats()
{
    return {{FormTools::tr("なし"), {}},
            {FormTools::tr("数値（1,234）"), "AFNumber_Format(0, 0, 0, 0, \"\", true);"},
            {FormTools::tr("金額（￥1,234）"), "AFNumber_Format(0, 0, 0, 0, \"\\uffe5\", true);"},
            {FormTools::tr("小数（1,234.56）"), "AFNumber_Format(2, 0, 0, 0, \"\", true);"},
            {FormTools::tr("パーセント（12%）"), "AFPercent_Format(0, 0);"},
            {FormTools::tr("日付（2026/01/31）"), "AFDate_FormatEx(\"yyyy/mm/dd\");"}};
}
const std::pair<const char*, const char*> kCalculations[] = {
    {"SUM", QT_TRANSLATE_NOOP("FormTools", "合計")}, {"PRD", QT_TRANSLATE_NOOP("FormTools", "かけ算")}, {"AVG", QT_TRANSLATE_NOOP("FormTools", "平均")},
    {"MIN", QT_TRANSLATE_NOOP("FormTools", "最小")}, {"MAX", QT_TRANSLATE_NOOP("FormTools", "最大")}};

std::vector<std::pair<int, Field>> allFields(const ToolContext& tools)
{
    std::vector<std::pair<int, Field>> all;
    tools.tab->perform([&](pdf::Document& d) {
        for (int p = 0; p < d.pageCount(); ++p)
            for (const Field& f : pdf::listFields(d, p))
                all.emplace_back(p, f);
    });
    return all;
}

bool askField(const ToolContext& tools, Field& f, bool isNew)
{
    ToolDialog dialog(tools.window, isNew ? FormTools::tr("欄を作る：%1").arg(typeName(f.type)) : FormTools::tr("欄の設定：%1").arg(typeName(f.type)), FormTools::tr("決定"));
    QFormLayout* rows = dialog.rows();
    auto* name = new QLineEdit(QString::fromStdString(f.name));
    rows->addRow(FormTools::tr("名前"), name);
    if (f.type == FieldType::Radio) {
        rows->addRow(QString(), new QLabel(FormTools::tr("同じ名前の丸は、どれか 1 つだけを選べます")));
        name->setEnabled(isNew);
    }
    auto* label = new QLineEdit(QString::fromStdString(f.label));
    label->setPlaceholderText(FormTools::tr("マウスを重ねたときに出す説明"));
    rows->addRow(FormTools::tr("説明"), label);
    const auto flag = [&](const QString& text, bool on) {
        auto* box = new QCheckBox(text);
        box->setChecked(on);
        rows->addRow(QString(), box);
        return box;
    };
    auto* required = flag(FormTools::tr("必ず入力する"), f.required);
    auto* readOnly = flag(FormTools::tr("入力できないようにする"), f.readOnly);

    QLineEdit* onState = nullptr;
    if (f.type == FieldType::Radio || f.type == FieldType::Check) {
        onState = new QLineEdit(QString::fromStdString(f.onState));
        onState->setPlaceholderText(FormTools::tr("空なら自動"));
        onState->setEnabled(isNew);
        rows->addRow(FormTools::tr("選んだときの値"), onState);
    }
    QPlainTextEdit* options = nullptr;
    QCheckBox *multi = nullptr, *editable = nullptr;
    if (f.type == FieldType::Combo || f.type == FieldType::List) {
        QStringList lines;
        for (const auto& [value, shown] : f.options)
            lines << (value == shown ? QString::fromStdString(shown) : QString::fromStdString(shown + "=" + value));
        options = new QPlainTextEdit(lines.join(u'\n'));
        options->setPlaceholderText(FormTools::tr("1 行に 1 つずつ。書き出す値を変えるときは「東京=tokyo」のように書く"));
        options->setMaximumHeight(110);
        rows->addRow(FormTools::tr("選ぶ項目"), options);
        if (f.type == FieldType::List)
            multi = flag(FormTools::tr("2 つ以上選べる"), f.multiSelect);
        else
            editable = flag(FormTools::tr("項目にない文字も入力できる"), f.editable);
    }
    QCheckBox *multiline = nullptr, *password = nullptr, *comb = nullptr;
    QSpinBox* maxLength = nullptr;
    QComboBox *format = nullptr, *calculate = nullptr;
    QLineEdit* sources = nullptr;
    if (f.type == FieldType::Text) {
        multiline = flag(FormTools::tr("2 行以上を入力できる"), f.multiline);
        password = flag(FormTools::tr("文字を隠す（●）"), f.password);
        maxLength = new QSpinBox;
        maxLength->setRange(0, 9999);
        maxLength->setSpecialValueText(FormTools::tr("決めない"));
        maxLength->setValue(f.maxLength);
        rows->addRow(FormTools::tr("文字数の上限"), maxLength);
        comb = flag(FormTools::tr("1 文字ずつのマス目にする（上限の数に分ける）"), f.comb);
        format = new QComboBox;
        for (const Format& each : formats())
            format->addItem(each.name, each.script);
        const QString current = QString::fromStdString(f.format).trimmed();
        if (!current.isEmpty() && format->findData(current) < 0)
            format->addItem(FormTools::tr("今の書式のまま"), current);
        format->setCurrentIndex(std::max(0, format->findData(current)));
        rows->addRow(FormTools::tr("書式"), format);
        calculate = new QComboBox;
        calculate->addItem(FormTools::tr("なし"), QString());
        for (const auto& [code, text] : kCalculations)
            calculate->addItem(FormTools::tr(text), QString::fromLatin1(code));
        sources = new QLineEdit;
        sources->setPlaceholderText(FormTools::tr("例：単価, 数量"));
        const QString script = QString::fromStdString(f.calculate);
        static const QRegularExpression simple(QStringLiteral("^\\s*AFSimple_Calculate\\(\\s*\"([A-Z]+)\"\\s*,\\s*new Array\\s*\\((.*)\\)\\s*\\);?\\s*$"));
        if (const auto m = simple.match(script); m.hasMatch()) {
            calculate->setCurrentIndex(std::max(0, calculate->findData(m.captured(1))));
            sources->setText(m.captured(2).remove(u'"'));
        } else if (!script.isEmpty()) {
            calculate->addItem(FormTools::tr("今の計算のまま"), "*");
            calculate->setCurrentIndex(calculate->count() - 1);
        }
        rows->addRow(FormTools::tr("計算"), calculate);
        rows->addRow(FormTools::tr("計算に使う欄の名前"), sources);
    }
    QComboBox* align = nullptr;
    WritingSwitch* writing = nullptr;
    QDoubleSpinBox* fontSize = nullptr;
    auto *color = new ColorButton(FormTools::tr("文字の色")), *border = new ColorButton(FormTools::tr("枠の色"), true), *fill = new ColorButton(FormTools::tr("背景の色"), true);
    const auto toColor = [](int64_t c) { return c < 0 ? QColor() : QColor(QRgb(0xFF000000u | uint32_t(c))); };
    color->setColor(toColor(f.color));
    border->setColor(toColor(f.border));
    fill->setColor(toColor(f.fill));
    if (f.type == FieldType::Text || f.type == FieldType::Combo) {
        align = new QComboBox;
        align->addItems({FormTools::tr("左（縦書きでは上）"), FormTools::tr("中央"), FormTools::tr("右（縦書きでは下）")});
        align->setCurrentIndex(std::clamp(f.align, 0, 2));
        rows->addRow(FormTools::tr("そろえ方"), align);
        writing = new WritingSwitch;
        writing->setVertical(f.vertical);
        rows->addRow(FormTools::tr("向き"), writing);
    }
    if (f.type != FieldType::Check && f.type != FieldType::Radio && f.type != FieldType::Signature) {
        fontSize = new QDoubleSpinBox;
        fontSize->setRange(0, 200);
        fontSize->setDecimals(1);
        fontSize->setSuffix(" pt");
        fontSize->setSpecialValueText(FormTools::tr("欄に合わせる"));
        fontSize->setValue(f.fontSize);
        rows->addRow(FormTools::tr("文字の大きさ"), fontSize);
    }
    rows->addRow(FormTools::tr("文字の色"), color);
    rows->addRow(FormTools::tr("枠の色"), border);
    rows->addRow(FormTools::tr("背景の色"), fill);
    name->selectAll();
    name->setFocus();
    dialog.check = [&] {
        QString problem;
        if (name->text().trimmed().isEmpty())
            problem = FormTools::tr("名前を入れてください");
        else if (options && options->toPlainText().trimmed().isEmpty())
            problem = FormTools::tr("選ぶ項目を 1 つ以上入れてください");
        else if (comb && comb->isChecked() && maxLength->value() == 0)
            problem = FormTools::tr("マス目にするときは、文字数の上限を決めてください");
        else if (calculate && !calculate->currentData().toString().isEmpty() && calculate->currentData() != "*" && sources->text().trimmed().isEmpty())
            problem = FormTools::tr("計算に使う欄の名前を入れてください");
        if (!problem.isEmpty())
            showInfo(&dialog, dialog.windowTitle(), problem);
        return problem.isEmpty();
    };
    if (!dialog.run())
        return false;

    f.name = name->text().trimmed().toStdString();
    f.label = label->text().trimmed().toStdString();
    f.required = required->isChecked();
    f.readOnly = readOnly->isChecked();
    if (onState)
        f.onState = onState->text().trimmed().toStdString();
    if (options) {
        f.options.clear();
        for (const QString& line : options->toPlainText().split(u'\n', Qt::SkipEmptyParts)) {
            const qsizetype at = line.indexOf(u'=');
            const QString shown = (at > 0 ? line.left(at) : line).trimmed(), value = at > 0 ? line.mid(at + 1).trimmed() : shown;
            f.options.emplace_back(value.toStdString(), shown.toStdString());
        }
    }
    if (multi)
        f.multiSelect = multi->isChecked();
    if (editable)
        f.editable = editable->isChecked();
    if (f.type == FieldType::Text) {
        f.comb = comb->isChecked();
        f.multiline = multiline->isChecked() && !f.comb; // マス目は 1 行だけ
        f.password = password->isChecked() && !f.comb;
        f.maxLength = maxLength->value();
        f.format = format->currentData().toString().toStdString();
        if (const QString kind = calculate->currentData().toString(); kind != "*") {
            QStringList names;
            for (const QString& s : sources->text().split(QRegularExpression(QStringLiteral("[,、]")), Qt::SkipEmptyParts))
                names << u'"' + s.trimmed().remove(u'"').remove(u'\\') + u'"';
            f.calculate = kind.isEmpty() ? std::string() : QStringLiteral("AFSimple_Calculate(\"%1\", new Array(%2));").arg(kind, names.join(QStringLiteral(", "))).toStdString();
        }
    }
    if (align)
        f.align = align->currentIndex();
    if (writing)
        f.vertical = writing->isVertical();
    if (fontSize)
        f.fontSize = float(fontSize->value());
    f.color = color->color().rgb() & 0xFFFFFF;
    f.border = border->color().isValid() ? int64_t(border->color().rgb() & 0xFFFFFF) : -1;
    f.fill = fill->color().isValid() ? int64_t(fill->color().rgb() & 0xFFFFFF) : -1;
    return true;
}

} // namespace

void placeField(const ToolContext& tools, FieldType type)
{
    tools.tab->view()->editing()->askArea([tools, type](int page, const QRectF& area) {
        Field f;
        f.type = type;
        const bool small = type == FieldType::Check || type == FieldType::Radio;
        QSizeF size = area.size();
        if (size.width() < 5 || size.height() < 5)
            size = small ? QSizeF(14, 14) : type == FieldType::List ? QSizeF(160, 60) : type == FieldType::Signature ? QSizeF(180, 60) : QSizeF(160, 20);
        f.area = {float(area.left()), float(area.top()), float(area.left() + size.width()), float(area.top() + size.height())};
        const auto all = allFields(tools);
        int n = 1;
        const auto used = [&](const QString& s) { return std::any_of(all.begin(), all.end(), [&](const auto& e) { return e.second.name == s.toStdString(); }); };
        if (type == FieldType::Radio) {
            for (const auto& [p, each] : all) // 続けて置く丸は、同じ組にすることが多い
                if (each.type == FieldType::Radio)
                    f.name = each.name;
        }
        if (f.name.empty()) {
            while (used(typeName(type) + QString::number(n)))
                ++n;
            f.name = (typeName(type) + QString::number(n)).toStdString();
        }
        if (askField(tools, f, true))
            tools.tab->worker()->edit([page, f](pdf::Document& d) { pdf::addField(d, page, f, stamp::paintField); });
    });
}

void editField(const ToolContext& tools, int page, const Field& field)
{
    Field f = field;
    if (askField(tools, f, false))
        tools.tab->worker()->edit([page, f](pdf::Document& d) { pdf::updateField(d, page, f, stamp::paintField); });
}

void detectFields(const ToolContext& tools)
{
    const QString title = FormTools::tr("入力欄を自動で見つける");
    ToolDialog dialog(tools.window, title, FormTools::tr("探して作る"));
    dialog.addPages(QString::number(tools.tab->view()->currentPage() + 1), tools.tab->view()->pageCount());
    dialog.addNote(FormTools::tr("罫線で囲まれた空の場所、下線だけの記入欄、□ を探して、入力欄を作ります。\n"
                                 "余分なものや足りないものは、あとから消したり足したりできます。まとめて元に戻すこともできます。"));
    if (!dialog.run())
        return;
    auto count = std::make_shared<int>(0);
    tools.tab->worker()->edit([pages = dialog.pages(), count](pdf::Document& d) {
        d.operation("欄の自動検出", [&] {
            for (const int page : pages)
                for (const Field& f : pdf::findFieldPlaces(d, page)) {
                    pdf::addField(d, page, f, stamp::paintField);
                    ++*count;
                }
        });
    });
    tools.tab->perform([](pdf::Document&) {});
    showInfo(tools.window, title, *count ? FormTools::tr("%1 個の入力欄を作りました").arg(*count) : FormTools::tr("入力欄になりそうな場所は見つかりませんでした"));
}

void orderFields(const ToolContext& tools)
{
    const int page = tools.tab->view()->currentPage();
    std::vector<Field> fields;
    tools.tab->perform([&](pdf::Document& d) { fields = pdf::listFields(d, page); });
    const QString title = FormTools::tr("入力順");
    if (fields.size() < 2) {
        showInfo(tools.window, title, FormTools::tr("今のページに、2 つ以上の欄がありません"));
        return;
    }
    ToolDialog dialog(tools.window, title, FormTools::tr("決定"));
    dialog.addNote(FormTools::tr("Tab キーで移る順番です。ドラッグで並べ替えます（%1 ページ）。").arg(page + 1));
    auto* list = new QListWidget;
    list->setDragDropMode(QAbstractItemView::InternalMove);
    list->setMinimumHeight(300);
    for (const Field& f : fields) {
        auto* item = new QListWidgetItem(QStringLiteral("%1（%2）").arg(QString::fromStdString(f.name), typeName(f.type)), list);
        item->setData(Qt::UserRole, f.id);
    }
    dialog.body()->addWidget(list, 1);
    if (!dialog.run())
        return;
    std::vector<int> ids;
    for (int i = 0; i < list->count(); ++i)
        ids.push_back(list->item(i)->data(Qt::UserRole).toInt());
    tools.tab->worker()->edit([page, ids](pdf::Document& d) { pdf::orderFields(d, page, ids); });
}

// ---- データの書き出しと読み込み

QByteArray toCsv(const std::vector<QStringList>& rows)
{
    QString out(QChar(0xFEFF)); // 表計算ソフトが UTF-8 と分かるように
    for (const QStringList& row : rows) {
        QStringList cells;
        for (QString cell : row) {
            if (cell.contains(u'"') || cell.contains(u',') || cell.contains(u'\n') || cell.contains(u'\r'))
                cell = u'"' + cell.replace(u'"', "\"\"") + u'"';
            cells << cell;
        }
        out += cells.join(u',') + "\r\n";
    }
    return out.toUtf8();
}

std::vector<QStringList> fromCsv(const QByteArray& data)
{
    QStringDecoder utf8(QStringDecoder::Utf8);
    QString text = utf8(data);
    if (utf8.hasError()) {
        // Qt は Shift_JIS を扱えないことがある。日本語版の Excel が書き出す CSV を読めるよう、OS の機能で変換する（932 は Windows の Shift_JIS）
        const std::string unreadable = FormTools::tr("この CSV の文字コードを読めません。UTF-8 で保存し直してください").toStdString();
#ifdef Q_OS_WIN
        const int length = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, data.constData(), int(data.size()), nullptr, 0);
        if (length <= 0)
            throw std::runtime_error(unreadable);
        text.resize(length);
        MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, data.constData(), int(data.size()), reinterpret_cast<wchar_t*>(text.data()), length);
#else
        const iconv_t converter = iconv_open("UTF-16LE", "CP932");
        if (converter == iconv_t(-1))
            throw std::runtime_error(unreadable);
        text.resize(data.size()); // 1 バイトが 2 文字以上になることはない
        char* from = const_cast<char*>(data.constData());
        char* to = reinterpret_cast<char*>(text.data());
        size_t fromLeft = size_t(data.size());
        size_t toLeft = size_t(text.size()) * sizeof(QChar);
        const bool converted = iconv(converter, &from, &fromLeft, &to, &toLeft) != size_t(-1);
        iconv_close(converter);
        if (!converted)
            throw std::runtime_error(unreadable);
        text.chop(qsizetype(toLeft / sizeof(QChar)));
#endif
    }
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    std::vector<QStringList> rows;
    QStringList row;
    QString cell;
    bool quoted = false;
    const auto endRow = [&] {
        row << cell;
        cell.clear();
        if (row.size() > 1 || !row[0].isEmpty())
            rows.push_back(row);
        row.clear();
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (quoted) {
            if (c != u'"')
                cell += c;
            else if (i + 1 < text.size() && text[i + 1] == u'"')
                cell += text[++i];
            else
                quoted = false;
        } else if (c == u'"') {
            quoted = true;
        } else if (c == u',') {
            row << cell;
            cell.clear();
        } else if (c == u'\n') {
            endRow();
        } else if (c != u'\r') {
            cell += c;
        }
    }
    if (!cell.isEmpty() || !row.isEmpty())
        endRow();
    return rows;
}

QByteArray toXfdf(const FormValues& values)
{
    QByteArray out;
    QXmlStreamWriter xml(&out);
    xml.setAutoFormatting(true);
    xml.writeStartDocument();
    xml.writeStartElement("xfdf");
    xml.writeDefaultNamespace("http://ns.adobe.com/xfdf/");
    xml.writeAttribute("http://www.w3.org/XML/1998/namespace", "space", "preserve");
    xml.writeStartElement("fields");
    for (const auto& [name, value] : values) {
        // 「.」で区切った名前は、入れ子にする
        const QStringList parts = QString::fromStdString(name).split(u'.');
        for (const QString& part : parts) {
            xml.writeStartElement("field");
            xml.writeAttribute("name", part);
        }
        for (const QString& v : QString::fromStdString(value).split(u'\n'))
            xml.writeTextElement("value", v);
        for (qsizetype i = 0; i < parts.size(); ++i)
            xml.writeEndElement();
    }
    xml.writeEndDocument();
    return out;
}

FormValues fromXfdf(const QByteArray& data)
{
    QXmlStreamReader xml(data);
    FormValues values;
    QStringList path;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == u"field") {
            path << xml.attributes().value("name").toString();
        } else if (xml.isStartElement() && xml.name() == u"value" && !path.isEmpty()) {
            const std::string name = path.join(u'.').toStdString(), value = xml.readElementText(QXmlStreamReader::IncludeChildElements).toStdString();
            if (!values.empty() && values.back().first == name)
                values.back().second += '\n' + value;
            else
                values.emplace_back(name, value);
        } else if (xml.isEndElement() && xml.name() == u"field" && !path.isEmpty()) {
            path.removeLast();
        }
    }
    if (xml.hasError())
        throw std::runtime_error(FormTools::tr("XFDF を読めません：%1").arg(xml.errorString()).toStdString());
    return values;
}

namespace {

// 書き出す値。丸の選択は、選ばれているものを 1 つだけ
FormValues currentValues(const ToolContext& tools)
{
    FormValues values;
    for (const auto& [page, f] : allFields(tools)) {
        if (f.type == FieldType::Button || f.type == FieldType::Signature)
            continue;
        const auto same = std::find_if(values.begin(), values.end(), [&f = f](const auto& v) { return v.first == f.name; });
        if (same == values.end())
            values.emplace_back(f.name, f.value);
        else if (f.type == FieldType::Radio && f.checked)
            same->second = f.value;
    }
    return values;
}

bool noFields(const ToolContext& tools, const QString& title, const FormValues& values)
{
    if (values.empty())
        showInfo(tools.window, title, FormTools::tr("この PDF には、入力欄がありません"));
    return values.empty();
}

} // namespace

void exportForm(const ToolContext& tools)
{
    const QString title = FormTools::tr("入力した内容を書き出す");
    const FormValues values = currentValues(tools);
    if (noFields(tools, title, values))
        return;
    const QString path = askOutput(tools, title, FormTools::tr("_入力"), FormTools::tr("CSV") + " (*.csv);;XFDF (*.xfdf)", ".csv");
    if (path.isEmpty())
        return;
    try {
        if (path.endsWith(".xfdf", Qt::CaseInsensitive)) {
            writeFile(path, toXfdf(values));
        } else {
            QStringList names, cells;
            for (const auto& [name, value] : values) {
                names << QString::fromStdString(name);
                cells << QString::fromStdString(value);
            }
            writeFile(path, toCsv({names, cells}));
        }
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
    }
}

void importForm(const ToolContext& tools)
{
    const QString title = FormTools::tr("入力する内容を読み込む");
    if (noFields(tools, title, currentValues(tools)))
        return;
    const QString path = QFileDialog::getOpenFileName(tools.window, title, QFileInfo(tools.tab->path()).absolutePath(), FormTools::tr("入力の内容") + " (*.csv *.xfdf)");
    if (path.isEmpty())
        return;
    try {
        FormValues values;
        if (path.endsWith(".xfdf", Qt::CaseInsensitive)) {
            values = fromXfdf(readFile(path));
        } else {
            const auto rows = fromCsv(readFile(path));
            if (rows.size() < 2)
                throw std::runtime_error(FormTools::tr("CSV の 1 行目に欄の名前、2 行目に値を書いてください").toStdString());
            for (qsizetype i = 0; i < std::min(rows[0].size(), rows[1].size()); ++i)
                values.emplace_back(rows[0][i].toStdString(), rows[1][i].toStdString());
        }
        auto count = std::make_shared<int>(0);
        tools.tab->worker()->edit([values, count](pdf::Document& d) { *count = pdf::fillForm(d, values, stamp::paintField); });
        tools.tab->perform([](pdf::Document&) {});
        showInfo(tools.window, title, *count ? FormTools::tr("%1 個の欄に入れました").arg(*count) : FormTools::tr("名前の合う欄がありませんでした"));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
    }
}

void mergeForm(const ToolContext& tools)
{
    const QString title = FormTools::tr("CSV から差し込んで PDF を作る");
    const FormValues current = currentValues(tools);
    if (noFields(tools, title, current))
        return;
    const QString source = QFileDialog::getOpenFileName(tools.window, title, QFileInfo(tools.tab->path()).absolutePath(), "CSV (*.csv)");
    if (source.isEmpty())
        return;
    std::vector<QStringList> rows;
    try {
        rows = fromCsv(readFile(source));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
        return;
    }
    QStringList matched, other;
    if (!rows.empty())
        for (const QString& column : rows[0])
            (std::any_of(current.begin(), current.end(), [&](const auto& v) { return v.first == column.toStdString(); }) ? matched : other) << column;
    if (rows.size() < 2 || matched.isEmpty()) {
        showInfo(tools.window, title, FormTools::tr("CSV の 1 行目に、PDF の欄と同じ名前を書いてください。\n\nこの PDF の欄：%1").arg([&] {
            QStringList names;
            for (const auto& [name, value] : current)
                names << QString::fromStdString(name);
            return names.mid(0, 30).join(QStringLiteral("、"));
        }()));
        return;
    }
    ToolDialog dialog(tools.window, title, FormTools::tr("作る"));
    dialog.rows()->addRow(FormTools::tr("作る数"), new QLabel(FormTools::tr("%1 件").arg(rows.size() - 1)));
    auto* used = new QLabel(matched.join(QStringLiteral("、")));
    used->setWordWrap(true);
    dialog.rows()->addRow(FormTools::tr("差し込む欄"), used);
    if (!other.isEmpty()) {
        auto* skipped = new QLabel(other.join(QStringLiteral("、")));
        skipped->setWordWrap(true);
        dialog.rows()->addRow(FormTools::tr("合う欄がない列"), skipped);
    }
    auto* kind = new QComboBox;
    kind->addItems({FormTools::tr("1 件ごとに別の PDF"), FormTools::tr("1 つの PDF にまとめる")});
    dialog.rows()->addRow(FormTools::tr("作り方"), kind);
    auto* naming = new QComboBox;
    naming->addItem(FormTools::tr("番号だけ"), -1);
    for (qsizetype i = 0; i < rows[0].size(); ++i)
        naming->addItem(FormTools::tr("番号と「%1」").arg(rows[0][i]), int(i));
    dialog.rows()->addRow(FormTools::tr("ファイル名"), naming);
    auto* flat = new QCheckBox(FormTools::tr("入力欄を紙面に焼き付ける（あとから変えられないようにする）"));
    flat->setChecked(true);
    dialog.body()->addWidget(flat);
    QObject::connect(kind, &QComboBox::currentIndexChanged, &dialog, [=](int i) { naming->setEnabled(i == 0); flat->setEnabled(i == 0); });
    if (!dialog.run())
        return;
    const bool together = kind->currentIndex() == 1;
    QString output = together ? askOutput(tools, title, FormTools::tr("_差し込み"), FormTools::tr("PDF ファイル (*.pdf)"), ".pdf")
                              : QFileDialog::getExistingDirectory(tools.window, FormTools::tr("保存するフォルダ"), QFileInfo(tools.tab->path()).absolutePath());
    if (output.isEmpty())
        return;
    QTemporaryDir folder;
    const QString copy = folder.filePath("form.pdf");
    if (const QString error = tools.tab->writeCopy(copy); !error.isEmpty()) {
        QMessageBox::warning(tools.window, title, error);
        return;
    }
    const QString base = QFileInfo(tools.tab->path()).completeBaseName();
    const bool ok = runInBackground(tools.window, tools.context, title, FormTools::tr("PDF を作っています…"), int(rows.size()) - 1,
                                    [&, password = tools.tab->password().toStdString(), column = naming->currentData().toInt(), flatten = flat->isChecked()](pdf::Context& context, TaskProgress& progress) {
        std::unique_ptr<pdf::Document> all = together ? std::make_unique<pdf::Document>(context) : nullptr;
        for (size_t r = 1; r < rows.size(); ++r) {
            if (!progress.step(int(r) - 1))
                return;
            FormValues values;
            for (qsizetype i = 0; i < std::min(rows[0].size(), rows[r].size()); ++i)
                values.emplace_back(rows[0][i].toStdString(), rows[r][i].toStdString());
            pdf::Document d(context, toPath(copy), password);
            pdf::fillForm(d, values, stamp::paintField);
            if (together) {
                std::vector<int> pages;
                for (int p = 0; p < d.pageCount(); ++p)
                    pages.push_back(p);
                pdf::insertPages(*all, all->pageCount(), d, pages, {}); // 入力した欄は焼き付けられる
                continue;
            }
            if (flatten)
                for (int p = 0; p < d.pageCount(); ++p)
                    pdf::flattenWidgets(d, p);
            QString name = QStringLiteral("%1_%2").arg(base).arg(int(r), 3, 10, QChar(u'0'));
            if (column >= 0 && column < rows[r].size())
                name += u'_' + QString(rows[r][column]).simplified().replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]")), QStringLiteral("_")).left(60);
            const QString path = QDir(output).filePath(name + ".pdf");
            if (QFile::exists(path))
                throw std::runtime_error(FormTools::tr("同じ名前のファイルがあるため、止めました：%1").arg(QDir::toNativeSeparators(path)).toStdString());
            d.saveAs(toPath(path));
        }
        if (all)
            all->saveAs(toPath(output));
    });
    if (ok && together)
        tools.open(output);
    else if (ok)
        showInfo(tools.window, title, FormTools::tr("%1 個の PDF を作りました。\n%2").arg(rows.size() - 1).arg(QDir::toNativeSeparators(output)));
}

void clearForm(const ToolContext& tools)
{
    if (noFields(tools, FormTools::tr("フォーム"), currentValues(tools)))
        return;
    if (confirm(tools.window, FormTools::tr("フォーム"), FormTools::tr("すべての入力欄を、はじめの値に戻しますか？"), FormTools::tr("戻す")))
        tools.tab->worker()->edit([](pdf::Document& d) { pdf::resetForm(d); });
}

void flattenForm(const ToolContext& tools)
{
    if (noFields(tools, FormTools::tr("フォーム"), currentValues(tools)))
        return;
    if (confirm(tools.window, FormTools::tr("フォーム"), FormTools::tr("入力した内容を紙面の一部にします。入力欄はなくなり、あとから書き換えられません（直後なら元に戻せます）。"), FormTools::tr("焼き付ける")))
        tools.tab->worker()->edit([](pdf::Document& d) {
            d.operation("入力欄の焼き付け", [&] {
                for (int p = 0; p < d.pageCount(); ++p)
                    pdf::flattenWidgets(d, p);
            });
        });
}

} // namespace pagiseal::app
