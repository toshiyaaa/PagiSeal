#pragma once

#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace pagiseal::app {

// PC に入っている Microsoft Office に頼んで、文書を PDF にする
enum class OfficeApp { None, Word, Excel, PowerPoint };

QString officeName(OfficeApp app);
// その形式の文書を開くソフト。対応していない形式なら None
OfficeApp officeFor(const QString& path);
bool isInstalled(OfficeApp app);
// files を変換するのに足りないソフトの名前
QStringList missingOffice(const QStringList& files, const std::function<bool(OfficeApp)>& installed = isInstalled);

// Office を 1 度だけ動かして、続けて変換する。裏のスレッドで使う。
// Office が閉じるまでには時間がかかることがあるので、消したあとも、閉じる作業だけが裏で続く
class OfficeBatch {
public:
    explicit OfficeBatch(std::function<bool()> cancelled = {});
    ~OfficeBatch();
    OfficeBatch(const OfficeBatch&) = delete;
    OfficeBatch& operator=(const OfficeBatch&) = delete;

    // source は複製してから開くので、変わらない。できないときは例外、途中でやめたら false
    bool convert(const QString& source, const QString& output);

private:
    struct State;
    std::function<bool()> m_cancelled;
    std::shared_ptr<State> m_state;
};

} // namespace pagiseal::app
