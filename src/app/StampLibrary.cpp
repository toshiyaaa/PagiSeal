#include "app/StampLibrary.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <stdexcept>

namespace pagiseal::app {

using stamp::StampTemplate;

namespace {

QList<StampLibrary*> g_libraries; // ウィンドウごとに 1 つ

void write(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        throw std::runtime_error(StampLibrary::tr("ファイルに書き込めません：%1").arg(file.errorString()).toStdString());
}

} // namespace

StampLibrary::StampLibrary(QObject* parent) : QObject(parent)
{
    load();
    g_libraries.append(this);
}

StampLibrary::~StampLibrary() { g_libraries.removeAll(this); }

void StampLibrary::announce()
{
    for (StampLibrary* library : g_libraries) {
        library->load();
        emit library->changed();
    }
}

QString StampLibrary::folder() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/stamps";
}

void StampLibrary::load()
{
    m_own.clear();
    const QDir dir(folder());
    for (const QString& name : dir.entryList({"*.json"}, QDir::Files)) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        if (auto s = StampTemplate::fromJson(QJsonDocument::fromJson(file.readAll()).object())) {
            s->id = QFileInfo(name).completeBaseName();
            m_own.push_back(std::move(*s));
        }
    }
    std::ranges::sort(m_own, [](const auto& a, const auto& b) { return a.name.localeAwareCompare(b.name) < 0; });
}

std::vector<StampTemplate> StampLibrary::all() const
{
    std::vector<StampTemplate> list = m_own;
    const auto& builtIn = stamp::builtInStamps();
    list.insert(list.end(), builtIn.begin(), builtIn.end());
    return list;
}

std::optional<StampTemplate> StampLibrary::find(const QString& id) const
{
    for (const StampTemplate& s : all())
        if (s.id == id)
            return s;
    return std::nullopt;
}

void StampLibrary::save(StampTemplate s)
{
    if (s.id.isEmpty() || s.id.startsWith("builtin-"))
        s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s.category = "mine";
    if (!QDir().mkpath(folder()))
        throw std::runtime_error(tr("印鑑を保存するフォルダを作れません").toStdString());
    write(folder() + '/' + s.id + ".json", QJsonDocument(s.toJson()).toJson());
    announce();
}

void StampLibrary::remove(const QString& id)
{
    const bool known = std::ranges::any_of(m_own, [&](const auto& s) { return s.id == id; });
    if (!known)
        return;
    if (!QFile::remove(folder() + '/' + id + ".json"))
        throw std::runtime_error(tr("印鑑を削除できません").toStdString());
    announce();
}

void StampLibrary::exportTo(const QString& file, const std::vector<StampTemplate>& stamps) const
{
    QJsonArray list;
    for (const StampTemplate& s : stamps)
        list.append(s.toJson());
    write(file, QJsonDocument(QJsonObject{{"format", "pagiseal-stamps"}, {"version", 1}, {"stamps", list}}).toJson());
}

int StampLibrary::importFrom(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error(tr("ファイルを読み込めません").toStdString());
    const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
    if (o["format"].toString() != "pagiseal-stamps")
        throw std::runtime_error(tr("PagiSeal の印鑑のファイルではありません").toStdString());
    int count = 0;
    for (const QJsonValue& v : o["stamps"].toArray())
        if (auto s = StampTemplate::fromJson(v.toObject())) {
            s->id.clear(); // ファイルの中の id は信用せず、新しく付ける
            save(std::move(*s));
            ++count;
        }
    return count;
}

StampLibrary::Profile StampLibrary::profile()
{
    const QSettings s;
    return {s.value("profile/name").toString(), s.value("profile/department").toString(), s.value("profile/company").toString()};
}

void StampLibrary::setProfile(const Profile& p)
{
    QSettings s;
    s.setValue("profile/name", p.name);
    s.setValue("profile/department", p.department);
    s.setValue("profile/company", p.company);
}

QStringList StampLibrary::recent() const { return QSettings().value("stamps/recent").toStringList(); }

void StampLibrary::use(const QString& id)
{
    QStringList ids = recent();
    if (!ids.isEmpty() && ids.front() == id)
        return;
    ids.removeAll(id);
    ids.prepend(id);
    QSettings().setValue("stamps/recent", ids.mid(0, 12));
    for (StampLibrary* library : g_libraries)
        emit library->changed();
}

int StampLibrary::nextSerial(const QString& id) { return QSettings().value("stamps/serial-" + id, 1).toInt(); }

void StampLibrary::setNextSerial(const QString& id, int value) { QSettings().setValue("stamps/serial-" + id, value); }

} // namespace pagiseal::app
