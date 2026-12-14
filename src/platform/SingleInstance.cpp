#include "platform/SingleInstance.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace pagiseal::app {

namespace {

constexpr qint64 kLimit = 1 << 20; // 受け取る文の長さの上限

// 利用者とサインインごとに分ける
QString addressFor(const QString& name)
{
    QString who = QDir::homePath();
#ifdef _WIN32
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    who += '/' + QString::number(session);
#endif
    const QString key = name + '-' + QString::fromLatin1(QCryptographicHash::hash(who.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
#ifdef _WIN32
    return key;
#else
    QString folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    // Flatpak では、同じアプリどうしで見えるのはこのフォルダだけ
    if (const QString id = qEnvironmentVariable("FLATPAK_ID"); !id.isEmpty())
        folder += "/app/" + id;
    if (folder.isEmpty() || !QDir().mkpath(folder))
        folder = QDir::tempPath();
    return folder + '/' + key;
#endif
}

} // namespace

SingleInstance::SingleInstance(const QString& name, QObject* parent) : QObject(parent), m_address(addressFor(name))
{
    m_lock = std::make_unique<QLockFile>((QDir::isAbsolutePath(m_address) ? m_address : QDir::tempPath() + '/' + m_address) + ".lock");
    m_lock->setStaleLockTime(0);
    m_first = m_lock->tryLock(0) || m_lock->error() != QLockFile::LockFailedError; // ロックを作れない環境では、ふつうに起動する
    if (!m_first)
        return;
    QLocalServer::removeServer(m_address); // 異常終了で残ったもの
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, &SingleInstance::accept);
    m_server.listen(m_address);
}

bool SingleInstance::send(const QStringList& files, int timeout) const
{
#ifdef _WIN32
    AllowSetForegroundWindow(ASFW_ANY); // 先に動いているほうが、自分の画面を前に出せるようにする
#endif
    const QByteArray token = qgetenv("XDG_ACTIVATION_TOKEN");
    const QByteArray message = QJsonDocument(QJsonObject{{"version", 1}, {"files", QJsonArray::fromStringList(files)}, {"token", QString::fromUtf8(token)}}).toJson(QJsonDocument::Compact) + '\n';
    const QDeadlineTimer deadline(timeout);
    while (!deadline.hasExpired()) {
        QLocalSocket socket;
        socket.connectToServer(m_address);
        if (!socket.waitForConnected(500)) { // 先のほうが、まだ起動の途中のことがある
            QThread::msleep(50);
            continue;
        }
        socket.write(message);
        while (!socket.canReadLine() && !deadline.hasExpired())
            if (!socket.waitForReadyRead(int(std::max<qint64>(1, deadline.remainingTime()))))
                break;
        return socket.readLine().trimmed() == "ok";
    }
    return false;
}

void SingleInstance::accept()
{
    while (QLocalSocket* socket = m_server.nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        const auto read = [this, socket] {
            if (!socket->canReadLine()) {
                if (socket->bytesAvailable() > kLimit)
                    socket->abort();
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(socket->readLine(kLimit)).object();
            if (o["version"].toInt() != 1) {
                socket->abort();
                return;
            }
            QStringList files;
            for (const QJsonValue& v : o["files"].toArray())
                files << v.toString();
            if (const QByteArray token = o["token"].toString().toUtf8(); !token.isEmpty())
                qputenv("XDG_ACTIVATION_TOKEN", token); // 画面を前に出すときに Qt が使う
            socket->write("ok\n");
            socket->flush();
            emit received(files);
        };
        connect(socket, &QLocalSocket::readyRead, this, read);
        read();
    }
}

} // namespace pagiseal::app
