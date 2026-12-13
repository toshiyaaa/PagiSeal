#include "core/stamp/DateText.h"

namespace pagiseal::stamp {

namespace {

struct Era {
    QDate start;
    QString name;
    QChar letter;
};

const Era* eraOf(const QDate& date)
{
    static const Era eras[] = {{{2019, 5, 1}, QStringLiteral("令和"), u'R'},
                               {{1989, 1, 8}, QStringLiteral("平成"), u'H'},
                               {{1926, 12, 25}, QStringLiteral("昭和"), u'S'},
                               {{1912, 7, 30}, QStringLiteral("大正"), u'T'},
                               {{1868, 1, 25}, QStringLiteral("明治"), u'M'}};
    for (const Era& e : eras)
        if (date >= e.start)
            return &e;
    return nullptr;
}

} // namespace

QString formatDateTime(const QDateTime& when, const QString& format)
{
    const QDate d = when.date();
    const QTime t = when.time();
    const Era* era = eraOf(d);
    const int eraYear = era ? d.year() - era->start.year() + 1 : d.year();
    const auto two = [](int v) { return QStringLiteral("%1").arg(v, 2, 10, QChar(u'0')); };
    const std::pair<QString, QString> tokens[] = {
        {"ggge", era ? era->name + (eraYear == 1 ? QStringLiteral("元") : QString::number(eraYear)) : QString::number(d.year())},
        {"ge", era ? era->letter + QString::number(eraYear) : QString::number(d.year())},
        {"yyyy", QString::number(d.year())},
        {"yy", two(d.year() % 100)},
        {"MM", two(d.month())},
        {"M", QString::number(d.month())},
        {"dd", two(d.day())},
        {"d", QString::number(d.day())},
        {"HH", two(t.hour())},
        {"H", QString::number(t.hour())},
        {"mm", two(t.minute())},
        {"ss", two(t.second())}};
    QString out;
    for (qsizetype i = 0; i < format.size();) {
        bool matched = false;
        for (const auto& [token, value] : tokens)
            if (QStringView(format).mid(i).startsWith(token)) {
                out += value;
                i += token.size();
                matched = true;
                break;
            }
        if (!matched)
            out += format[i++];
    }
    return out;
}

} // namespace pagiseal::stamp
