#include "app/FontCatalog.h"

#include "app/EditLayer.h"
#include "app/Setup.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtEndian>

#include <algorithm>

namespace pagiseal::app {

namespace {

// 範囲を外れた読み出しは 0 にする（壊れたファイルでも止まらない）
struct Bytes {
    const uchar* data = nullptr;
    qint64 size = 0;
    quint32 at(qint64 i, int bytes) const
    {
        quint32 v = 0;
        for (int b = 0; b < bytes; ++b)
            v = v << 8 | (i + b >= 0 && i + b < size ? data[i + b] : 0u);
        return v;
    }
    Bytes part(qint64 from, qint64 count) const { return from < 0 || from >= size ? Bytes{} : Bytes{data + from, std::min(count, size - from)}; }
};

Bytes tableOf(const Bytes& file, qint64 base, const char* tag)
{
    const quint32 wanted = qFromBigEndian<quint32>(tag), count = file.at(base + 4, 2);
    for (quint32 i = 0; i < count; ++i)
        if (file.at(base + 12 + 16 * i, 4) == wanted)
            return file.part(file.at(base + 12 + 16 * i + 8, 4), file.at(base + 12 + 16 * i + 12, 4));
    return {};
}

// 名前の表から読む。Windows 用の、日本語（0x411）か英語（0x409）
QString nameOf(const Bytes& names, int id, int language)
{
    const quint32 count = names.at(2, 2), strings = names.at(4, 2);
    for (quint32 i = 0; i < count; ++i) {
        const qint64 record = 6 + 12 * qint64(i);
        if (names.at(record, 2) != 3 || int(names.at(record + 4, 2)) != language || int(names.at(record + 6, 2)) != id)
            continue;
        QString s;
        for (quint32 k = 0; k + 1 < names.at(record + 8, 2); k += 2)
            s += QChar(ushort(names.at(strings + names.at(record + 10, 2) + k, 2)));
        return s.trimmed();
    }
    return {};
}

// 大文字と小文字、空白と記号の違いをなくす
QString key(const QString& name)
{
    QString out;
    for (const QChar c : name.normalized(QString::NormalizationForm_KC).toLower())
        if (c.isLetterOrNumber())
            out += c;
    if (out.endsWith("regular"))
        out.chop(7);
    return out;
}

QString weightName(int weight)
{
    const std::pair<int, QString> names[] = {{250, QObject::tr("とても細い")}, {350, QObject::tr("細い")}, {450, QObject::tr("標準")}, {550, QObject::tr("中くらい")},
                                             {650, QObject::tr("やや太い")},   {750, QObject::tr("太い")}, {2000, QObject::tr("とても太い")}};
    for (const auto& [limit, name] : names)
        if (weight <= limit)
            return name;
    return {};
}

void addFace(std::vector<FontFamily>& families, const QString& family, bool japanese, FontFace face)
{
    auto it = std::find_if(families.begin(), families.end(), [&](const FontFamily& f) { return f.name == family; });
    if (it == families.end())
        it = families.insert(families.end(), {family, japanese, {}});
    const auto same = std::find_if(it->faces.begin(), it->faces.end(), [&](const FontFace& f) { return f.weight == face.weight && f.italic == face.italic; });
    if (same != it->faces.end())
        return;
    it->faces.insert(std::upper_bound(it->faces.begin(), it->faces.end(), face, [](const FontFace& a, const FontFace& b) { return std::pair(a.italic, a.weight) < std::pair(b.italic, b.weight); }), std::move(face));
}

void readFile(const QString& path, std::vector<FontFamily>& families)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const uchar* mapped = file.map(0, file.size());
    if (!mapped)
        return;
    const Bytes all{mapped, file.size()};
    const bool collection = all.at(0, 4) == 0x74746366; // ttcf
    const int count = collection ? int(std::min(all.at(8, 4), 64u)) : 1;
    for (int index = 0; index < count; ++index) {
        const qint64 base = collection ? all.at(12 + 4 * index, 4) : 0;
        const quint32 kind = all.at(base, 4);
        if (kind != 0x00010000 && kind != 0x4F54544F && kind != 0x74727565) // TrueType・OTTO・true
            continue;
        const Bytes os2 = tableOf(all, base, "OS/2"), names = tableOf(all, base, "name"), axes = tableOf(all, base, "fvar");
        if (os2.size < 78 || !pdf::mayEmbed(os2.at(8, 2)) || tableOf(all, base, "cmap").size == 0)
            continue;
        const QString english = nameOf(names, 1, 0x409), local = nameOf(names, 1, 0x411);
        const quint32 pages = os2.size >= 86 ? os2.at(78, 4) : 0; // 対応している文字コード
        // ほかの国の書体にも、かなが入っていることがある
        const bool others = pages & (1u << 18 | 1u << 19 | 1u << 20 | 1u << 21);
        const bool japanese = (os2.at(46, 4) >> 17 & 1) && (pages & 1u << 17 || pages == 0 || !local.isEmpty()) && (!others || !local.isEmpty());
        if (!japanese && (pages & 1u << 31 || !(os2.at(42, 4) & 1))) // 絵文字や記号だけの書体
            continue;
        QString family = nameOf(names, 16, 0x411);
        for (const QString& other : {local, nameOf(names, 16, 0x409), english})
            if (family.isEmpty())
                family = other;
        family = family.normalized(QString::NormalizationForm_KC);
        if (family.isEmpty() || family.startsWith(u'@') || family.startsWith(u'.'))
            continue;

        FontFace face;
        face.weight = std::clamp(int(os2.at(4, 2)), 1, 1000);
        const quint32 selection = os2.at(62, 2);
        face.italic = selection & 1;
        face.file = pdf::FontFile(std::filesystem::path(path.toStdU16String()), index);
        face.screen = QFont(english.isEmpty() ? local : english);
        face.screen.setBold(selection & 1u << 5);
        face.screen.setItalic(face.italic);
        face.screen.setHintingPreference(QFont::PreferNoHinting); // 小さい文字でも、紙の上と同じ字間にする
        const QString script = nameOf(names, 6, 0x409);
        for (const QString& name : {script, nameOf(names, 4, 0x409), nameOf(names, 4, 0x411), english + ' ' + nameOf(names, 2, 0x409), local + ' ' + nameOf(names, 2, 0x409)})
            if (const QString k = key(name); !k.isEmpty() && !face.keys.contains(k))
                face.keys << k;

        // 太さを変えられる書体は、標準と太字を出す
        int low = 0, high = 0;
        for (quint32 i = 0; i < axes.at(8, 2); ++i)
            if (const qint64 axis = axes.at(4, 2) + i * qint64(axes.at(10, 2)); axes.at(axis, 4) == 0x77676874) { // wght
                low = int(axes.at(axis + 4, 2));
                high = int(axes.at(axis + 12, 2));
            }
        if (high > low) {
            const QString stem = script.section(u'-', 0, 0);
            for (const auto& [weight, name] : {std::pair<int, QString>{300, "Light"}, {400, "Regular"}, {700, "Bold"}}) {
                if (weight < low || weight > high)
                    continue;
                FontFace one = face;
                one.weight = one.file.weight = weight;
                one.screen.setWeight(QFont::Weight(weight));
                one.keys = {key(stem + name), key(english.section(u' ', 0, -1) + name)};
                one.style = weightName(weight);
                addFace(families, family, japanese, one);
            }
            continue;
        }
        face.style = weightName(face.weight) + (face.italic ? QObject::tr("・斜め") : QString());
        addFace(families, family, japanese, face);
    }
}

std::vector<FontFamily> scan()
{
    std::vector<FontFamily> families;
    // アプリに入れてある書体を先に読む。同じ名前の書体が PC にあっても、こちらを使う
    QStringList folders{QString::fromStdU16String(fontFolder().u16string())};
    folders += QStandardPaths::standardLocations(QStandardPaths::FontsLocation);
#ifdef Q_OS_WIN
    folders << qEnvironmentVariable("SystemRoot", "C:/Windows") + "/Fonts" << qEnvironmentVariable("LOCALAPPDATA") + "/Microsoft/Windows/Fonts";
#else
    // Flatpak の中では、PC に入っている書体が /run/host に見える
    folders << "/run/host/fonts" << "/run/host/local-fonts" << "/run/host/user-fonts" << "/usr/local/share/fonts" << "/usr/share/fonts";
#endif
    folders.removeDuplicates();
    QStringList seen;
    for (const QString& folder : folders) {
        QDirIterator files(folder, {"*.ttf", "*.ttc", "*.otf"}, QDir::Files, QDirIterator::Subdirectories);
        QStringList paths;
        while (files.hasNext())
            paths << files.next();
        paths.sort(Qt::CaseInsensitive);
        for (const QString& path : paths)
            if (const QString real = QFileInfo(path).canonicalFilePath().toLower(); !seen.contains(real)) {
                seen << real;
                readFile(path, families);
            }
    }
    const QStringList order{"游ゴシック", "游明朝", "メイリオ", "BIZ UDゴシック", "BIZ UD明朝", "MS ゴシック", "MS 明朝", "MS Pゴシック", "MS P明朝", "BIZ UDPゴシック", "BIZ UDP明朝", "Noto Sans JP", "Noto Serif JP"};
    const auto rank = [&](const FontFamily& f) {
        const int at = int(order.indexOf(f.name));
        return f.japanese ? (at >= 0 ? at : f.name.contains("UI") ? 101 : 100) : 200;
    };
    std::sort(families.begin(), families.end(), [&](const FontFamily& a, const FontFamily& b) { return std::pair(rank(a), a.name) < std::pair(rank(b), b.name); });
    return families;
}

} // namespace

const std::vector<FontFamily>& installedFonts()
{
    static const std::vector<FontFamily> families = scan();
    return families;
}

std::vector<FontFamily> readFontFile(const QString& path)
{
    std::vector<FontFamily> families;
    readFile(path, families);
    return families;
}

const FontFace* findFont(const QString& pdfName, QString* family)
{
    QString name = pdfName;
    if (name.size() > 7 && name[6] == u'+') // 一部だけを入れたフォントに付く印
        name = name.mid(7);
    const QString wanted = key(name);
    if (wanted.isEmpty())
        return nullptr;
    for (const FontFamily& f : installedFonts())
        for (const FontFace& face : f.faces)
            if (face.keys.contains(wanted)) {
                if (family)
                    *family = f.name;
                return &face;
            }
    return nullptr;
}

FontFace substituteFont(const std::string& pdfName, bool serif, bool bold)
{
    if (const FontFace* same = findFont(QString::fromStdString(pdfName)))
        return *same;
    FontFace face;
    face.file = similarFont(serif, bold);
    face.screen = QFont(serif ? QStringLiteral("BIZ UDMincho") : QStringLiteral("BIZ UDGothic"));
    face.screen.setBold(bold);
    face.screen.setHintingPreference(QFont::PreferNoHinting);
    face.weight = bold ? 700 : 400;
    return face;
}

} // namespace pagiseal::app
