#pragma once

#include "core/pdf/Marks.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pagiseal::pdf {

using Bytes = std::vector<unsigned char>;
// 外部のサーバーへの要求（POST。body が空なら GET）。失敗したら例外を投げる
using HttpRequest = std::function<Bytes(const std::string& url, const std::string& contentType, const Bytes& body)>;

// 証明書ファイル（.p12/.pfx）の中身
struct IdentityInfo {
    std::string name, organization, issuer;
    int64_t from = 0, until = 0;
    bool selfSigned = false;
};
IdentityInfo readIdentity(const Bytes& file, const std::string& password); // 開けなければ PasswordError か PdfError
// 自分用の証明書を作る。相手の PC では、初めは信頼済みにならない
Bytes createIdentity(const std::string& name, const std::string& organization, const std::string& email, const std::string& password, int years);

struct SignRequest {
    int page = 0;
    int field = 0;       // 既にある署名欄の id。0 なら area に新しく作る
    fz_rect area{};      // ページの座標（pt）
    Appearance look;     // 印影や名前。大きさが 0 なら見えない署名
    std::string name, reason, location;
    Bytes identity;
    std::string password;
    std::string timestampUrl; // 空なら PC の時計の時刻だけ
    bool validationData = false; // 失効情報も入れる（長期保管）
    HttpRequest http;
};
// 今の内容に署名して、別のファイルに書き出す。この文書は変わらない
void signDocument(const Document& document, const std::filesystem::path& output, const SignRequest& request);

enum class Trust { Trusted, SelfSigned, UnknownIssuer, Expired, NotYetValid, Revoked, Unknown };

struct SignatureInfo {
    int page = -1;
    int field = 0;
    std::string fieldName;
    IdentityInfo signer;
    std::string reason, location;
    int64_t time = 0;          // 署名した人の PC の時刻
    int64_t timestamp = 0;     // 時刻認証局の時刻（なければ 0）
    std::string timestampName; // 時刻認証局の名前
    bool timestampTrusted = false; // 時刻認証局が、信頼できる認証局の証明書を持っている
    bool checked = false;      // 内容を確かめられたか
    bool intact = false;       // 署名した範囲が変わっていない
    bool coversAll = false;    // ファイルの終わりまでが署名の範囲
    bool allowedChanges = false; // 署名後に足された内容が、許された変更（注釈・入力など）だけ
    Trust trust = Trust::Unknown;
    std::string certificate;   // 証明書（PEM）。信頼する証明書に加えるときに使う
    std::string problem;       // 確かめられなかった理由
};
// trusted は、利用者が信頼すると決めた証明書（PEM）
std::vector<SignatureInfo> verifySignatures(const Document& document, const std::vector<std::string>& trusted);

// まだ署名していない署名欄
struct SignaturePlace {
    int page = 0, field = 0;
    std::string name;
    fz_rect area{};
};
std::vector<SignaturePlace> emptySignatureFields(const Document& document);

} // namespace pagiseal::pdf
