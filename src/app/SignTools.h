#pragma once

#include "app/ToolDialog.h"
#include "core/pdf/Form.h"
#include "core/pdf/Signature.h"
#include "core/stamp/Drawing.h"
#include "core/stamp/StampTemplate.h"

#include <QStringList>

namespace pagiseal::app {

void signPdf(const ToolContext& tools);
void signField(const ToolContext& tools, int page, const pdf::Field& field); // 既にある署名欄に
void showSignatures(const ToolContext& tools);
void createCertificate(const ToolContext& tools);

// 署名の見た目。印影を左、文字を右に置く。どちらかだけなら中央に大きく置く
stamp::Drawing signatureLook(QSizeF size, const std::optional<stamp::StampTemplate>& stamp, const stamp::StampValues& values, const QStringList& lines);
pdf::HttpRequest webRequest(); // 時刻認証局などへの要求。裏のスレッドで使う

struct Verdict {
    enum class Level { Good, Caution, Bad } level = Level::Bad;
    QString title;
    QStringList details;
};
Verdict judge(const pdf::SignatureInfo& signature); // 確かめた結果の言葉

std::vector<std::string> trustedCertificates(); // 利用者が信頼すると決めた証明書（PEM）

} // namespace pagiseal::app
