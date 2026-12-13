#pragma once

#include <QDateTime>
#include <QString>

namespace pagiseal::stamp {

// 日時を文字にする。和暦は OS に頼らず計算する。
// yyyy yy MM M dd d HH H mm ss、ggge（令和8、最初の年は「元」）、ge（R8）。ほかの文字はそのまま
QString formatDateTime(const QDateTime& when, const QString& format);

} // namespace pagiseal::stamp
