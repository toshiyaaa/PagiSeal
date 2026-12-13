#include "app/Recovery.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUuid>

namespace pagiseal::app {

QString Recovery::folder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/recovery"; }

Recovery::Recovery(const QString& original)
    : m_base(folder() + '/' + QUuid::createUuid().toString(QUuid::WithoutBraces)), m_original(original)
{
    QDir().mkpath(folder());
    m_lock = std::make_unique<QLockFile>(m_base + ".lock");
    m_lock->setStaleLockTime(0);
    m_lock->tryLock(0);
}

Recovery::~Recovery() { discard(); }

void Recovery::commit()
{
    QFile::remove(file());
    if (!QFile::rename(workFile(), file()))
        return;
    QFile::setPermissions(file(), QFile::ReadOwner | QFile::WriteOwner);
    QFile note(m_base + ".txt");
    if (note.open(QIODevice::WriteOnly))
        note.write(m_original.toUtf8());
}

void Recovery::discard()
{
    QFile::remove(file());
    QFile::remove(workFile());
    QFile::remove(m_base + ".txt");
}

std::vector<Recovery::Item> Recovery::leftovers()
{
    std::vector<Item> items;
    const QDir dir(folder());
    for (const QFileInfo& f : dir.entryInfoList({"*.txt"}, QDir::Files, QDir::Time)) {
        const QString base = dir.filePath(f.completeBaseName());
        QLockFile lock(base + ".lock");
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0))
            continue; // 別の PagiSeal が編集中
        QFile note(f.filePath());
        if (note.open(QIODevice::ReadOnly) && QFile::exists(base + ".pdf"))
            items.push_back({base + ".pdf", QString::fromUtf8(note.readAll()), QFileInfo(base + ".pdf").lastModified()});
    }
    return items;
}

void Recovery::remove(const Item& item)
{
    const QString base = item.file.chopped(4);
    QFile::remove(item.file);
    QFile::remove(base + ".txt");
    QFile::remove(base + ".lock");
}

} // namespace pagiseal::app
