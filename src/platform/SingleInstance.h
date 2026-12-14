// 2 つ目に起動した PagiSeal が、先に動いているほうへファイルを渡すための通信。同じ利用者の中だけで使う
#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QObject>
#include <QStringList>

#include <memory>

namespace pagiseal::app {

class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(const QString& name, QObject* parent = nullptr);

    bool isFirst() const { return m_first; }
    // 先に動いているほうへ渡す。受け取ったと返ってこなければ false（自分で開く）
    bool send(const QStringList& files, int timeout = 5000) const;

signals:
    void received(const QStringList& files); // 空のときは、画面を前に出すだけ

private:
    void accept();

    QString m_address;
    std::unique_ptr<QLockFile> m_lock;
    QLocalServer m_server;
    bool m_first = false;
};

} // namespace pagiseal::app
