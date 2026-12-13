#pragma once

#include <QDateTime>
#include <QLockFile>
#include <QString>

#include <memory>
#include <vector>

namespace pagiseal::app {

// 異常終了に備えた、編集中の内容の控え（1 つの PDF に 1 つ）。
// 使用中はロックするので、別に動いている PagiSeal の控えを取り違えない
class Recovery {
public:
    explicit Recovery(const QString& original);
    ~Recovery(); // 控えを消す

    QString file() const { return m_base + ".pdf"; }
    QString workFile() const { return m_base + ".part.pdf"; } // 書き終わったら commit する
    void commit();
    void discard(); // 保存したので、控えはいらない

    struct Item {
        QString file;
        QString original;
        QDateTime when;
    };
    static std::vector<Item> leftovers(); // 前回、閉じずに終わったもの
    static void remove(const Item& item);

private:
    static QString folder();
    QString m_base;
    QString m_original;
    std::unique_ptr<QLockFile> m_lock;
};

} // namespace pagiseal::app
