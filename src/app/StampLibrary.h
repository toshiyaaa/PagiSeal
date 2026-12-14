#pragma once

#include "core/stamp/StampTemplate.h"

#include <QObject>

namespace pagiseal::app {

// 自分で作った印鑑と、印鑑に入れる氏名などの保存場所
class StampLibrary : public QObject {
    Q_OBJECT
public:
    explicit StampLibrary(QObject* parent = nullptr);
    ~StampLibrary() override;

    // 自作と内蔵のすべて
    std::vector<stamp::StampTemplate> all() const;
    const std::vector<stamp::StampTemplate>& own() const { return m_own; }
    std::optional<stamp::StampTemplate> find(const QString& id) const;

    // id が空なら新しく加える。書き込めなければ例外
    void save(stamp::StampTemplate stamp);
    void remove(const QString& id);
    void exportTo(const QString& file, const std::vector<stamp::StampTemplate>& stamps) const;
    int importFrom(const QString& file); // 取り込んだ数

    struct Profile {
        QString name, department, company;
    };
    static Profile profile();
    static void setProfile(const Profile& profile);

    QStringList recent() const;
    void use(const QString& id); // 使った印鑑を、最近の先頭にする
    static int nextSerial(const QString& id);
    static void setNextSerial(const QString& id, int value);

signals:
    void changed();

private:
    void load();
    void announce(); // すべてのウィンドウの一覧を、今の内容にする
    QString folder() const;
    std::vector<stamp::StampTemplate> m_own;
};

} // namespace pagiseal::app
