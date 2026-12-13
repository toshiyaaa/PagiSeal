#include "app/PageRange.h"

#include <QCoreApplication>
#include <QInputDialog>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>

namespace pagiseal::app {

namespace {
class PageRange {
    Q_DECLARE_TR_FUNCTIONS(PageRange)
};
} // namespace

std::optional<std::vector<int>> parsePages(const QString& given, int count)
{
    QString text = given.normalized(QString::NormalizationForm_KC);
    for (const char16_t c : {u'〜', u'~', u'–', u'—', u'ー', u'−', u'‐'})
        text.replace(QChar(c), u'-');
    text.replace(u'、', u',');
    static const QRegularExpression part(QStringLiteral(R"(^\s*(\d+)?\s*(-)?\s*(\d+)?\s*$)"));
    std::vector<int> pages;
    QSet<int> seen;
    for (const QString& piece : text.split(u',', Qt::SkipEmptyParts)) {
        if (piece.trimmed().isEmpty())
            continue;
        const auto m = part.match(piece);
        if (!m.hasMatch() || (m.captured(1).isEmpty() && m.captured(3).isEmpty()))
            return std::nullopt;
        const bool range = !m.captured(2).isEmpty();
        if (!range && !m.captured(3).isEmpty())
            return std::nullopt;
        const int first = m.captured(1).isEmpty() ? 1 : m.captured(1).toInt();
        const int last = !range ? first : m.captured(3).isEmpty() ? count : m.captured(3).toInt();
        if (first < 1 || last < 1 || first > count || last > count)
            return std::nullopt;
        const int step = first <= last ? 1 : -1;
        for (int p = first;; p += step) {
            if (!seen.contains(p)) {
                seen.insert(p);
                pages.push_back(p - 1);
            }
            if (p == last)
                break;
        }
    }
    if (pages.empty())
        return std::nullopt;
    return pages;
}

std::vector<int> askPages(QWidget* parent, const QString& title, const QString& label, const QString& initial, int count)
{
    QString text = initial;
    while (true) {
        bool ok = false;
        text = QInputDialog::getText(parent, title, label + u'\n' + PageRange::tr("例：1-3, 5, 8-（全 %1 ページ）").arg(count),
                                     QLineEdit::Normal, text, &ok);
        if (!ok)
            return {};
        if (const auto pages = parsePages(text, count))
            return *pages;
        QMessageBox::information(parent, title, PageRange::tr("ページの指定を読み取れません。1 から %1 の番号で入力してください").arg(count));
    }
}

} // namespace pagiseal::app
