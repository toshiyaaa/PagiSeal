#include "app/TextPicker.h"

#include "app/FontCatalog.h"
#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/PageView.h"
#include "core/pdf/Redact.h"
#include "core/pdf/TextEditor.h"
#include "core/pdf/TextSearch.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>

namespace pagiseal::app {

namespace {

class TextPicker {
    Q_DECLARE_TR_FUNCTIONS(TextPicker)
};

// 見つかったものの一覧。はじめはすべて選んである
class HitList {
public:
    HitList(ToolDialog& dialog, const ToolContext& tools) : m_tools(tools)
    {
        m_list = new QListWidget;
        m_list->setMinimumSize(560, 260);
        m_list->setAccessibleName(TextPicker::tr("見つかった場所"));
        dialog.body()->addWidget(m_list, 1);
        auto* row = new QHBoxLayout;
        m_status = new QLabel;
        row->addWidget(m_status, 1);
        for (const bool on : {true, false}) {
            auto* button = new QPushButton(on ? TextPicker::tr("すべて選ぶ") : TextPicker::tr("すべて外す"));
            button->setAutoDefault(false);
            QObject::connect(button, &QPushButton::clicked, m_list, [this, on] {
                for (int i = 0; i < m_list->count(); ++i)
                    m_list->item(i)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
            });
            row->addWidget(button);
        }
        dialog.body()->addLayout(row);
        QObject::connect(m_list, &QListWidget::currentRowChanged, m_list, [this](int i) {
            if (i >= 0 && i < int(hits.size()))
                m_tools.tab->view()->goToPage(hits[size_t(i)].page, hits[size_t(i)].areas.empty() ? 0 : std::max(0.f, hits[size_t(i)].areas[0].y0 - 100));
        });
    }
    void show(std::vector<PickedText> found)
    {
        hits = std::move(found);
        m_list->clear();
        for (const PickedText& h : hits) {
            auto* item = new QListWidgetItem(TextPicker::tr("%1 ページ：%2【%3】%4").arg(h.page + 1).arg(h.before, h.match, h.after), m_list);
            item->setCheckState(Qt::Checked);
        }
        m_status->setText(hits.empty() ? TextPicker::tr("見つかりませんでした") : TextPicker::tr("%1 か所見つかりました").arg(hits.size()));
    }
    std::vector<PickedText> chosen() const
    {
        std::vector<PickedText> result;
        for (int i = 0; i < m_list->count(); ++i)
            if (m_list->item(i)->checkState() == Qt::Checked)
                result.push_back(hits[size_t(i)]);
        return result;
    }
    std::vector<PickedText> hits;

private:
    const ToolContext& m_tools;
    QListWidget* m_list;
    QLabel* m_status;
};

QPushButton* addSearchButton(ToolDialog& dialog)
{
    auto* button = new QPushButton(TextPicker::tr("探す"));
    button->setAutoDefault(false);
    dialog.rows()->addRow(QString(), button);
    return button;
}

QString context(const QString& text, qsizetype from, qsizetype length, bool before)
{
    return (before ? text.mid(std::max<qsizetype>(0, from - 16), std::min<qsizetype>(16, from)) : text.mid(from + length, 16)).simplified();
}

} // namespace

std::vector<TextPattern> textPatterns()
{
    // 区切りは、半角のハイフンのほか、長音や全角の横線で書かれていることもある
    const QString d = QStringLiteral("[-‐‑–—−ー()（） ]{0,2}");
    return std::vector<TextPattern>{
        {"phone", TextPicker::tr("電話番号"), "(?<![0-9])(?:\\+81|0)" + d + "[0-9]{1,4}" + d + "[0-9]{1,4}" + d + "[0-9]{3,4}(?![0-9])"},
        {"mail", TextPicker::tr("メールアドレス"), "[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)+"},
        {"number", TextPicker::tr("マイナンバー（12 桁の数字）"), "(?<![0-9])[0-9]{4}" + d + "[0-9]{4}" + d + "[0-9]{4}(?![0-9])"},
        {"card", TextPicker::tr("カード番号（14〜16 桁の数字）"), "(?<![0-9])[0-9]{4}" + d + "[0-9]{4,6}" + d + "[0-9]{4,5}(?:" + d + "[0-9]{1,4})?(?![0-9])"},
        {"zip", TextPicker::tr("郵便番号"), "〒? ?(?<![0-9])[0-9]{3}[-‐‑–—−ー][0-9]{4}(?![-0-9])"},
        {"address", TextPicker::tr("住所"), "(?:北海道|東京都|(?:京都|大阪)府|[一-龠]{2,3}県)[^\\n、。,]{4,40}"},
        {"date", TextPicker::tr("日付（生年月日など）"), "(?:(?:明治|大正|昭和|平成|令和)(?:[0-9]{1,2}|元)|[12][0-9]{3})[年./-] ?[0-9]{1,2}[月./-] ?[0-9]{1,2}日?"},
        {"bank", TextPicker::tr("口座番号（普通・当座のあとの数字）"), "(?:普通|当座)[^0-9\\n]{0,8}[0-9]{6,8}"}};
}

QString halfWidth(const QString& text)
{
    QString out = text;
    for (QChar& c : out)
        if (c.unicode() >= 0xFF01 && c.unicode() <= 0xFF5E)
            c = QChar(c.unicode() - 0xFEE0);
        else if (c.unicode() == 0x3000)
            c = u' ';
    return out;
}

std::vector<PickedText> findPatterns(const pdf::Document& document, int page, const QStringList& expressions)
{
    const std::vector<pdf::TextChar> chars = document.textChars(page);
    QString text;
    std::vector<size_t> source; // text の各文字が、何番目の文字か
    for (size_t i = 0; i < chars.size(); ++i) {
        const QString s = QString::fromUcs4(&chars[i].code, 1);
        for (qsizetype k = 0; k < s.size(); ++k)
            source.push_back(i);
        text += s;
        if (chars[i].lineEnd) {
            text += u'\n';
            source.push_back(i);
        }
    }
    const QString flat = halfWidth(text);
    std::vector<PickedText> found;
    std::vector<bool> taken(size_t(flat.size()), false);
    for (const QString& expression : expressions) {
        const QRegularExpression re(expression, QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        if (!re.isValid())
            continue;
        for (auto it = re.globalMatch(flat); it.hasNext();) {
            const auto m = it.next();
            const qsizetype from = m.capturedStart(), length = m.capturedLength();
            if (length <= 0 || std::any_of(taken.begin() + from, taken.begin() + from + length, [](bool b) { return b; }))
                continue;
            std::fill(taken.begin() + from, taken.begin() + from + length, true);
            PickedText hit{page, context(text, from, length, true), text.mid(from, length).simplified(), context(text, from, length, false), {}, -1, 0, {}};
            size_t previous = size_t(-1);
            bool fresh = true;
            for (qsizetype i = from; i < from + length; ++i) {
                const size_t k = source[size_t(i)];
                if (k == previous)
                    continue;
                previous = k;
                const fz_rect r = fz_rect_from_quad(chars[k].quad);
                if (fresh)
                    hit.areas.push_back(r);
                else
                    hit.areas.back() = fz_union_rect(hit.areas.back(), r);
                fresh = chars[k].lineEnd;
            }
            found.push_back(std::move(hit));
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const PickedText& a, const PickedText& b) { return a.areas[0].y0 < b.areas[0].y0; });
    return found;
}

std::vector<PickedText> findInLines(const pdf::Document& document, int page, const QString& find, const QString& replacement, bool matchCase)
{
    std::vector<PickedText> found;
    const std::vector<pdf::TextLine> lines = pdf::listLines(document, page);
    for (size_t i = 0; i < lines.size(); ++i) {
        const QString text = QString::fromStdString(lines[i].text);
        qsizetype at = 0;
        while ((at = text.indexOf(find, at, matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive)) >= 0) {
            PickedText hit{page, context(text, at, find.size(), true), text.mid(at, find.size()), context(text, at, find.size(), false), {lines[i].area}, int(i), 0, replacement};
            // 同じ文字が、行の中で何番目か
            for (qsizetype p = text.indexOf(hit.match); p >= 0 && p < at; p = text.indexOf(hit.match, p + 1))
                ++hit.occurrence;
            found.push_back(std::move(hit));
            at += find.size();
        }
    }
    return found;
}

QStringList replaceInLines(pdf::Document& document, std::vector<PickedText> chosen)
{
    // 行の後ろから直すと、前にある一致の番号が変わらない
    std::stable_sort(chosen.begin(), chosen.end(), [](const PickedText& a, const PickedText& b) {
        return a.page != b.page ? a.page < b.page : a.line != b.line ? a.line > b.line : a.occurrence > b.occurrence;
    });
    QStringList problems;
    std::map<int, std::vector<pdf::TextLine>> lines;
    for (const PickedText& h : chosen) {
        auto [it, added] = lines.try_emplace(h.page);
        if (added)
            it->second = pdf::listLines(document, h.page);
        pdf::TextEditOptions options;
        options.line = h.line;
        options.occurrence = h.occurrence;
        const pdf::TextLine& line = it->second[size_t(h.line)];
        options.fallbackFont = substituteFont(line.font, line.serif, line.bold).file;
        try {
            pdf::replaceText(document, h.page, h.match.toStdString(), h.replacement.toStdString(), options);
        } catch (const pdf::PdfError& e) {
            problems << TextPicker::tr("%1 ページ「%2」：%3").arg(h.page + 1).arg(h.match, QString::fromUtf8(e.what()));
        }
    }
    if (!chosen.empty() && problems.size() == qsizetype(chosen.size()))
        throw std::runtime_error(problems.join(u'\n').toStdString());
    return problems;
}

void replaceAllText(const ToolContext& tools)
{
    ToolDialog dialog(tools.window, TextPicker::tr("本文の検索と置換"), TextPicker::tr("選んだ場所を置き換える"));
    auto* find = new QLineEdit;
    auto* to = new QLineEdit;
    auto* matchCase = new QCheckBox(TextPicker::tr("大文字と小文字を区別する"));
    dialog.rows()->addRow(TextPicker::tr("探す文字"), find);
    dialog.rows()->addRow(TextPicker::tr("置き換える文字"), to);
    dialog.rows()->addRow(QString(), matchCase);
    QPushButton* search = addSearchButton(dialog);
    HitList list(dialog, tools);
    dialog.addNote(TextPicker::tr("行をまたぐ文字は見つかりません。画像になっている文字は置き換えられません。"));
    const auto run = [&] {
        std::vector<PickedText> found;
        if (const QString what = find->text(); !what.isEmpty())
            tools.tab->perform([&, what, with = to->text(), exact = matchCase->isChecked()](pdf::Document& d) {
                for (int p = 0; p < d.pageCount(); ++p) {
                    const auto here = findInLines(d, p, what, with, exact);
                    found.insert(found.end(), here.begin(), here.end());
                }
            });
        list.show(std::move(found));
    };
    QObject::connect(search, &QPushButton::clicked, &dialog, run);
    QObject::connect(find, &QLineEdit::returnPressed, &dialog, run);
    dialog.check = [&] {
        if (find->hasFocus() && list.hits.empty())
            return false;
        return !list.chosen().empty();
    };
    if (!dialog.run())
        return;
    std::vector<PickedText> chosen = list.chosen();
    for (PickedText& h : chosen)
        h.replacement = to->text();
    auto problems = std::make_shared<QStringList>();
    tools.tab->worker()->edit([chosen, problems](pdf::Document& d) { *problems = replaceInLines(d, chosen); });
    // 変更のあとで動くので、結果がそろっている
    tools.tab->perform([](pdf::Document&) {});
    if (!problems->isEmpty() && problems->size() < qsizetype(chosen.size()))
        showInfo(tools.window, TextPicker::tr("本文の検索と置換"), TextPicker::tr("次の場所は置き換えられませんでした。\n\n%1").arg(problems->join(u'\n')));
}

void markTextForRedaction(const ToolContext& tools)
{
    ToolDialog dialog(tools.window, TextPicker::tr("文字を探して、塗りつぶす印を付ける"), TextPicker::tr("選んだ場所に印を付ける"));
    auto* words = new QPlainTextEdit;
    words->setMaximumHeight(70);
    words->setPlaceholderText(TextPicker::tr("氏名など。1 行に 1 つずつ"));
    dialog.rows()->addRow(TextPicker::tr("探す言葉"), words);
    QSettings settings;
    const QStringList saved = settings.value("redact/patterns").toStringList();
    std::vector<QCheckBox*> boxes;
    auto* kinds = new QGridLayout;
    for (const TextPattern& p : textPatterns()) {
        auto* box = new QCheckBox(p.name);
        box->setChecked(saved.contains(p.id));
        kinds->addWidget(box, int(boxes.size()) / 2, int(boxes.size()) % 2);
        boxes.push_back(box);
    }
    dialog.rows()->addRow(TextPicker::tr("種類"), kinds);
    QPushButton* search = addSearchButton(dialog);
    HitList list(dialog, tools);
    dialog.addNote(TextPicker::tr("見落としや、余分なものが含まれることがあります。必ず一覧と紙面で確かめてください。画像の中の文字は見つかりません。"
                                  "\nここでは印を付けるだけです。消すには、あとで［塗った所を消す］を選びます。"));
    QObject::connect(search, &QPushButton::clicked, &dialog, [&] {
        QStringList expressions, ids;
        for (const QString& word : words->toPlainText().split(u'\n', Qt::SkipEmptyParts)) {
            // 文字の間に空白や改行が入っていても見つける
            QStringList letters;
            for (const char32_t c : halfWidth(word).remove(u' ').toStdU32String())
                letters << QRegularExpression::escape(QString::fromUcs4(&c, 1));
            if (!letters.isEmpty())
                expressions << letters.join(QStringLiteral("\\s*"));
        }
        for (size_t i = 0; i < boxes.size(); ++i)
            if (boxes[i]->isChecked()) {
                ids << textPatterns()[i].id;
                expressions << textPatterns()[i].expression;
            }
        settings.setValue("redact/patterns", ids);
        std::vector<PickedText> found;
        tools.tab->perform([&](pdf::Document& d) {
            for (int p = 0; p < d.pageCount(); ++p) {
                const auto here = findPatterns(d, p, expressions);
                found.insert(found.end(), here.begin(), here.end());
            }
        });
        list.show(std::move(found));
    });
    dialog.check = [&] { return !list.chosen().empty(); };
    if (!dialog.run())
        return;
    tools.tab->worker()->edit([chosen = list.chosen()](pdf::Document& d) {
        d.operation("墨消しの印", [&] {
            std::map<int, std::vector<fz_rect>> areas;
            for (const PickedText& h : chosen)
                areas[h.page].insert(areas[h.page].end(), h.areas.begin(), h.areas.end());
            for (const auto& [page, list] : areas)
                pdf::markForRedaction(d, page, list);
        });
    });
}

} // namespace pagiseal::app
