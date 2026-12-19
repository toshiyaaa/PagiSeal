#include "core/pdf/Signature.h"

#include "core/pdf/Appearance.h"

#include <openssl/bio.h>
#include <openssl/cms.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ocsp.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/rand.h>
#include <openssl/ts.h>
#include <openssl/x509_vfy.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>

namespace fs = std::filesystem;

namespace pagiseal::pdf {

namespace {

template <auto Free>
struct Deleter {
    template <class T>
    void operator()(T* p) const { Free(p); }
};
template <class T, auto Free>
using Ptr = std::unique_ptr<T, Deleter<Free>>;
using Bio = Ptr<BIO, BIO_free_all>;
using Cert = Ptr<X509, X509_free>;
using Key = Ptr<EVP_PKEY, EVP_PKEY_free>;
using Cms = Ptr<CMS_ContentInfo, CMS_ContentInfo_free>;
using Store = Ptr<X509_STORE, X509_STORE_free>;
using P12 = Ptr<PKCS12, PKCS12_free>;
struct FreeCerts {
    void operator()(STACK_OF(X509)* s) const { sk_X509_pop_free(s, X509_free); }
};
using Certs = std::unique_ptr<STACK_OF(X509), FreeCerts>;

[[noreturn]] void fail(const std::string& message)
{
    ERR_clear_error();
    throw PdfError(FZ_ERROR_LIBRARY, message);
}

Bio bytesBio(const Bytes& data) { return Bio(BIO_new_mem_buf(data.data(), int(data.size()))); }

Bytes takeBytes(BIO* bio)
{
    char* p = nullptr;
    const long n = BIO_get_mem_data(bio, &p);
    return {p, p + n};
}

template <class T, class F>
Bytes derOf(T* object, F encode)
{
    unsigned char* out = nullptr;
    const int n = encode(object, &out);
    if (n <= 0)
        fail("証明書の情報を書き出せません");
    Bytes bytes(out, out + n);
    OPENSSL_free(out);
    return bytes;
}

std::string entryOf(const X509_NAME* name, int nid)
{
    const int at = X509_NAME_get_index_by_NID(name, nid, -1);
    if (at < 0)
        return {};
    unsigned char* text = nullptr;
    const int n = ASN1_STRING_to_UTF8(&text, X509_NAME_ENTRY_get_data(X509_NAME_get_entry(name, at)));
    std::string s(reinterpret_cast<char*>(text), size_t(std::max(0, n)));
    OPENSSL_free(text);
    return s;
}

std::string displayName(const X509_NAME* name)
{
    for (const int nid : {NID_commonName, NID_organizationName, NID_organizationalUnitName, NID_pkcs9_emailAddress})
        if (std::string s = entryOf(name, nid); !s.empty())
            return s;
    return {};
}

int64_t timeOf(const ASN1_TIME* t)
{
    std::tm tm{};
    if (!t || !ASN1_TIME_to_tm(t, &tm))
        return 0;
#ifdef _WIN32
    return int64_t(_mkgmtime(&tm));
#else
    return int64_t(timegm(&tm));
#endif
}

bool isSelfSigned(X509* c) { return X509_self_signed(c, 1) == 1; }

IdentityInfo infoOf(X509* c)
{
    IdentityInfo i;
    i.name = displayName(X509_get_subject_name(c));
    i.organization = entryOf(X509_get_subject_name(c), NID_organizationName);
    i.issuer = displayName(X509_get_issuer_name(c));
    i.from = timeOf(X509_get0_notBefore(c));
    i.until = timeOf(X509_get0_notAfter(c));
    i.selfSigned = isSelfSigned(c);
    return i;
}

struct Identity {
    Key key;
    Cert cert;
    Certs chain;
};

Identity openIdentity(const Bytes& file, const std::string& password)
{
    const unsigned char* p = file.data();
    P12 p12(d2i_PKCS12(nullptr, &p, long(file.size())));
    if (!p12)
        fail("証明書ファイル（.p12・.pfx）として読み込めません");
    EVP_PKEY* key = nullptr;
    X509* cert = nullptr;
    STACK_OF(X509)* chain = nullptr;
    if (!PKCS12_parse(p12.get(), password.c_str(), &key, &cert, &chain)) {
        const unsigned long error = ERR_peek_last_error();
        ERR_clear_error();
        if (ERR_GET_REASON(error) == PKCS12_R_MAC_VERIFY_FAILURE)
            throw PasswordError(FZ_ERROR_ARGUMENT, "証明書のパスワードが違います");
        fail("証明書ファイルを開けません。古い暗号方式のファイルは、今の方式で書き出し直してください");
    }
    Identity id{Key(key), Cert(cert), Certs(chain)};
    if (!id.key || !id.cert)
        fail("この証明書ファイルには、署名に使う秘密鍵が入っていません");
    return id;
}

Bytes digestOf(const unsigned char* data, size_t size)
{
    Bytes hash(32);
    unsigned int n = 0;
    EVP_Digest(data, size, hash.data(), &n, EVP_sha256(), nullptr);
    return hash;
}

// 時刻認証局に、署名の値のハッシュを送り、時刻の証明を受け取る
Bytes requestTimestamp(const SignRequest& request, const ASN1_OCTET_STRING* signature)
{
    const Bytes hash = digestOf(ASN1_STRING_get0_data(signature), size_t(ASN1_STRING_length(signature)));
    Ptr<TS_REQ, TS_REQ_free> query(TS_REQ_new());
    Ptr<TS_MSG_IMPRINT, TS_MSG_IMPRINT_free> imprint(TS_MSG_IMPRINT_new());
    Ptr<X509_ALGOR, X509_ALGOR_free> algorithm(X509_ALGOR_new());
    X509_ALGOR_set0(algorithm.get(), OBJ_nid2obj(NID_sha256), V_ASN1_NULL, nullptr);
    TS_MSG_IMPRINT_set_algo(imprint.get(), algorithm.get());
    TS_MSG_IMPRINT_set_msg(imprint.get(), const_cast<unsigned char*>(hash.data()), int(hash.size()));
    Ptr<ASN1_INTEGER, ASN1_INTEGER_free> nonce(ASN1_INTEGER_new());
    uint64_t random = 0;
    RAND_bytes(reinterpret_cast<unsigned char*>(&random), sizeof random);
    ASN1_INTEGER_set_uint64(nonce.get(), random >> 1);
    TS_REQ_set_version(query.get(), 1);
    TS_REQ_set_msg_imprint(query.get(), imprint.get());
    TS_REQ_set_nonce(query.get(), nonce.get());
    TS_REQ_set_cert_req(query.get(), 1);
    const Bytes answer = request.http(request.timestampUrl, "application/timestamp-query", derOf(query.get(), i2d_TS_REQ));
    const unsigned char* p = answer.data();
    Ptr<TS_RESP, TS_RESP_free> response(d2i_TS_RESP(nullptr, &p, long(answer.size())));
    if (!response)
        fail("時刻認証局からの返事を読み取れません");
    Ptr<TS_VERIFY_CTX, TS_VERIFY_CTX_free> check(TS_REQ_to_TS_VERIFY_CTX(query.get(), nullptr));
    TS_VERIFY_CTX_set_flags(check.get(), TS_VFY_VERSION | TS_VFY_IMPRINT | TS_VFY_NONCE);
    if (TS_RESP_verify_response(check.get(), response.get()) != 1)
        fail("時刻認証局からの返事が正しくありません");
    return derOf(TS_RESP_get_token(response.get()), i2d_PKCS7);
}

constexpr size_t kSignatureSpace = 40000; // 証明書の束と時刻の証明が入る大きさ

struct Signer {
    pdf_pkcs7_signer base{}; // 先頭に置く（MuPDF に渡す）
    const SignRequest* request = nullptr;
    const Identity* identity = nullptr;
    std::string error;

    // C++ の例外を MuPDF の中に通さない
    int sign(const Bytes& content, unsigned char* out, size_t size)
    {
        try {
            Bio data = bytesBio(content);
            Cms cms(CMS_sign(nullptr, nullptr, identity->chain.get(), nullptr, CMS_BINARY | CMS_DETACHED | CMS_PARTIAL | CMS_CADES));
            if (!cms)
                fail("署名を作れません");
            CMS_SignerInfo* si = CMS_add1_signer(cms.get(), identity->cert.get(), identity->key.get(), EVP_sha256(),
                                                 CMS_BINARY | CMS_DETACHED | CMS_CADES | CMS_NOSMIMECAP);
            if (!si || !CMS_final(cms.get(), data.get(), nullptr, CMS_BINARY | CMS_DETACHED))
                fail("この証明書では署名できません");
            if (!request->timestampUrl.empty()) {
                const Bytes token = requestTimestamp(*request, CMS_SignerInfo_get0_signature(si));
                Ptr<ASN1_STRING, ASN1_STRING_free> value(ASN1_STRING_type_new(V_ASN1_SEQUENCE));
                ASN1_STRING_set(value.get(), token.data(), int(token.size()));
                if (!CMS_unsigned_add1_attr_by_NID(si, NID_id_smime_aa_timeStampToken, V_ASN1_SEQUENCE, value.get(), -1))
                    fail("時刻の証明を入れられません");
            }
            const Bytes der = derOf(cms.get(), i2d_CMS_ContentInfo);
            if (der.size() > size)
                fail("署名の情報が大きすぎます");
            std::copy(der.begin(), der.end(), out);
            return int(der.size());
        } catch (const std::exception& e) {
            error = e.what();
            return -1;
        }
    }
};

// fz_throw のある関数に、後始末の要るオブジェクトを置かない。範囲を抜けたあとでも、MSVC の longjmp はもう一度後始末を
// 行うことがある（ARM64 で二重に解放された）。createDigest に取り込まれないように、別の関数のままにする
#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int signContent(Signer* signer, const unsigned char* data, size_t length, unsigned char* digest, size_t size) noexcept
{
    try {
        return signer->sign(Bytes(data, data + length), digest, size);
    } catch (...) { // sign の外で起きるのは、メモリー不足だけ
        return -1;
    }
}

int createDigest(fz_context* c, pdf_pkcs7_signer* base, fz_stream* in, unsigned char* digest, size_t size)
{
    auto* signer = reinterpret_cast<Signer*>(base);
    fz_buffer* all = fz_read_all(c, in, 1 << 20);
    const int n = signContent(signer, all->data, all->len, digest, size);
    fz_drop_buffer(c, all);
    if (n < 0)
        fz_throw(c, FZ_ERROR_LIBRARY, "%s", signer->error.c_str());
    return n;
}

// 署名のあとに、証明書と失効情報を足す（PAdES B-LT）
void addValidationData(Document& work, const Bytes& cmsBytes, const HttpRequest& http)
{
    const unsigned char* p = cmsBytes.data();
    Cms cms(d2i_CMS_ContentInfo(nullptr, &p, long(cmsBytes.size())));
    if (!cms)
        return;
    Certs certs(CMS_get1_certs(cms.get()));
    if (!certs)
        certs.reset(sk_X509_new_null());
    // 時刻の証明に入っている証明書も調べる
    if (STACK_OF(CMS_SignerInfo)* signers = CMS_get0_SignerInfos(cms.get()); signers && sk_CMS_SignerInfo_num(signers) > 0) {
        CMS_SignerInfo* si = sk_CMS_SignerInfo_value(signers, 0);
        const int at = CMS_unsigned_get_attr_by_NID(si, NID_id_smime_aa_timeStampToken, -1);
        if (at >= 0) {
            const ASN1_TYPE* value = X509_ATTRIBUTE_get0_type(CMS_unsigned_get_attr(si, at), 0);
            const unsigned char* d = value ? ASN1_STRING_get0_data(value->value.sequence) : nullptr;
            Ptr<PKCS7, PKCS7_free> token(d ? d2i_PKCS7(nullptr, &d, ASN1_STRING_length(value->value.sequence)) : nullptr);
            if (token && PKCS7_type_is_signed(token.get()) && token->d.sign->cert)
                for (int i = 0; i < sk_X509_num(token->d.sign->cert); ++i) {
                    X509* extra = sk_X509_value(token->d.sign->cert, i);
                    X509_up_ref(extra);
                    sk_X509_push(certs.get(), extra);
                }
        }
    }
    std::vector<Bytes> ocsps, crls, all;
    // 足りない発行元の証明書は、証明書に書かれた場所から取る
    for (int i = 0; i < sk_X509_num(certs.get()) && i < 12; ++i) {
        X509* cert = sk_X509_value(certs.get(), i);
        all.push_back(derOf(cert, i2d_X509));
        if (isSelfSigned(cert))
            continue;
        X509* issuer = nullptr;
        const auto findIssuer = [&] {
            for (int k = 0; k < sk_X509_num(certs.get()) && !issuer; ++k)
                if (X509_check_issued(sk_X509_value(certs.get(), k), cert) == X509_V_OK)
                    issuer = sk_X509_value(certs.get(), k);
        };
        findIssuer();
        if (!issuer) {
            auto* access = static_cast<AUTHORITY_INFO_ACCESS*>(X509_get_ext_d2i(cert, NID_info_access, nullptr, nullptr));
            for (int k = 0; access && k < sk_ACCESS_DESCRIPTION_num(access) && !issuer; ++k) {
                const ACCESS_DESCRIPTION* d = sk_ACCESS_DESCRIPTION_value(access, k);
                if (OBJ_obj2nid(d->method) != NID_ad_ca_issuers || d->location->type != GEN_URI)
                    continue;
                const ASN1_STRING* uri = d->location->d.uniformResourceIdentifier;
                const Bytes data = http({reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri)), size_t(ASN1_STRING_length(uri))}, {}, {});
                const unsigned char* q = data.data();
                if (X509* found = d2i_X509(nullptr, &q, long(data.size())))
                    sk_X509_push(certs.get(), found);
                findIssuer();
            }
            AUTHORITY_INFO_ACCESS_free(access);
        }
        bool known = false;
        STACK_OF(OPENSSL_STRING)* urls = X509_get1_ocsp(cert);
        if (issuer && urls && sk_OPENSSL_STRING_num(urls) > 0) {
            Ptr<OCSP_REQUEST, OCSP_REQUEST_free> query(OCSP_REQUEST_new());
            OCSP_request_add0_id(query.get(), OCSP_cert_to_id(nullptr, cert, issuer));
            try {
                const Bytes answer = http(sk_OPENSSL_STRING_value(urls, 0), "application/ocsp-request", derOf(query.get(), i2d_OCSP_REQUEST));
                const unsigned char* q = answer.data();
                Ptr<OCSP_RESPONSE, OCSP_RESPONSE_free> response(d2i_OCSP_RESPONSE(nullptr, &q, long(answer.size())));
                known = response && OCSP_response_status(response.get()) == OCSP_RESPONSE_STATUS_SUCCESSFUL;
                if (known)
                    ocsps.push_back(answer);
            } catch (const std::exception&) {
                // 下の方法（CRL）を試す
            }
        }
        X509_email_free(urls);
        auto* points = static_cast<CRL_DIST_POINTS*>(known ? nullptr : X509_get_ext_d2i(cert, NID_crl_distribution_points, nullptr, nullptr));
        for (int k = 0; points && k < sk_DIST_POINT_num(points) && !known; ++k) {
            const DIST_POINT* d = sk_DIST_POINT_value(points, k);
            if (!d->distpoint || d->distpoint->type != 0)
                continue;
            for (int n = 0; n < sk_GENERAL_NAME_num(d->distpoint->name.fullname) && !known; ++n) {
                const GENERAL_NAME* name = sk_GENERAL_NAME_value(d->distpoint->name.fullname, n);
                if (name->type != GEN_URI)
                    continue;
                const ASN1_STRING* uri = name->d.uniformResourceIdentifier;
                const std::string url(reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri)), size_t(ASN1_STRING_length(uri)));
                if (url.rfind("http", 0) != 0)
                    continue;
                const Bytes data = http(url, {}, {});
                const unsigned char* q = data.data();
                Ptr<X509_CRL, X509_CRL_free> crl(d2i_X509_CRL(nullptr, &q, long(data.size())));
                if (crl) {
                    crls.push_back(data);
                    known = true;
                }
            }
        }
        CRL_DIST_POINTS_free(points);
        if (!known)
            fail("証明書「" + infoOf(cert).name + "」の失効情報を取れないため、長期保管用の情報を入れられません");
    }
    ERR_clear_error();
    fz_context* c = work.ctx();
    work.operation("Validation data", [&] {
        pdf_obj* dss = nullptr;
        guard(c, [&] { dss = pdf_dict_puts_dict(c, pdf_dict_get(c, pdf_trailer(c, work.pdf()), PDF_NAME(Root)), "DSS", 4); });
        const std::pair<const char*, const std::vector<Bytes>*> lists[] = {{"Certs", &all}, {"OCSPs", &ocsps}, {"CRLs", &crls}};
        for (const auto& list : lists) {
            const char* name = list.first;
            for (const Bytes& item : *list.second) {
                BufferHandle buffer(c);
                guard(c, [&] {
                    if (!pdf_dict_gets(c, dss, name))
                        pdf_dict_puts_drop(c, dss, name, pdf_new_array(c, work.pdf(), 4));
                    buffer.ref() = fz_new_buffer_from_copied_data(c, item.data(), item.size());
                    pdf_array_push_drop(c, pdf_dict_gets(c, dss, name), pdf_add_stream(c, work.pdf(), buffer.get(), nullptr, 0));
                });
            }
        }
    });
}

void saveIncrement(Document& work, const fs::path& path)
{
    const std::string name = toUtf8(path);
    fz_context* c = work.ctx();
    guard(c, [&] {
        pdf_write_options options = pdf_default_write_options;
        options.do_incremental = 1;
        options.do_encrypt = PDF_ENCRYPT_KEEP;
        pdf_save_document(c, work.pdf(), name.c_str(), &options);
    });
}

Bytes signatureContents(const Document& document, pdf_obj* field)
{
    fz_context* c = document.ctx();
    char* text = nullptr;
    size_t size = 0;
    guard(c, [&] { size = pdf_signature_contents(c, document.pdf(), field, &text); });
    Bytes bytes(text, text + size);
    fz_free(c, text);
    return bytes;
}

pdf_annot* findWidgetById(fz_context* c, pdf_page* page, int id)
{
    for (pdf_annot* a = pdf_first_widget(c, page); a; a = pdf_next_widget(c, a))
        if (pdf_to_num(c, pdf_annot_obj(c, a)) == id)
            return a;
    fz_throw(c, FZ_ERROR_ARGUMENT, "署名欄が見つかりません");
}

Store trustStore(const std::vector<std::string>& trusted)
{
    Store store(X509_STORE_new());
#ifdef _WIN32
    X509_STORE_load_store(store.get(), "org.openssl.winstore://");
#else
    X509_STORE_set_default_paths(store.get());
#endif
    for (const std::string& pem : trusted) {
        Bio bio(BIO_new_mem_buf(pem.data(), int(pem.size())));
        while (Cert cert{PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr)})
            X509_STORE_add_cert(store.get(), cert.get());
    }
    X509_STORE_set_flags(store.get(), X509_V_FLAG_PARTIAL_CHAIN); // 署名者の証明書そのものを信頼できるようにする
    ERR_clear_error();
    return store;
}

Trust trustOf(X509_STORE* store, X509* cert, STACK_OF(X509)* chain, int64_t when)
{
    Ptr<X509_STORE_CTX, X509_STORE_CTX_free> check(X509_STORE_CTX_new());
    X509_STORE_CTX_init(check.get(), store, cert, chain);
    X509_VERIFY_PARAM_set_time(X509_STORE_CTX_get0_param(check.get()), time_t(when));
    if (X509_verify_cert(check.get()) == 1)
        return Trust::Trusted;
    const int error = X509_STORE_CTX_get_error(check.get());
    ERR_clear_error();
    switch (error) {
    case X509_V_ERR_CERT_HAS_EXPIRED: return Trust::Expired;
    case X509_V_ERR_CERT_NOT_YET_VALID: return Trust::NotYetValid;
    case X509_V_ERR_CERT_REVOKED: return Trust::Revoked;
    case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
    case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN: return sk_X509_num(chain) > 1 ? Trust::UnknownIssuer : Trust::SelfSigned;
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
    case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE: return Trust::UnknownIssuer;
    default: return Trust::Unknown;
    }
}

// 時刻の証明を確かめる
void readTimestamp(CMS_SignerInfo* si, SignatureInfo& info, X509_STORE* store)
{
    const int at = CMS_unsigned_get_attr_by_NID(si, NID_id_smime_aa_timeStampToken, -1);
    if (at < 0)
        return;
    const ASN1_TYPE* value = X509_ATTRIBUTE_get0_type(CMS_unsigned_get_attr(si, at), 0);
    if (!value || value->type != V_ASN1_SEQUENCE)
        return;
    const unsigned char* d = ASN1_STRING_get0_data(value->value.sequence);
    Ptr<PKCS7, PKCS7_free> token(d2i_PKCS7(nullptr, &d, ASN1_STRING_length(value->value.sequence)));
    if (!token || !PKCS7_type_is_signed(token.get()))
        return;
    Ptr<TS_TST_INFO, TS_TST_INFO_free> stamp(PKCS7_to_TS_TST_INFO(token.get()));
    if (!stamp)
        return;
    const ASN1_OCTET_STRING* signature = CMS_SignerInfo_get0_signature(si);
    TS_MSG_IMPRINT* imprint = TS_TST_INFO_get_msg_imprint(stamp.get());
    const ASN1_OBJECT* algorithm = nullptr;
    X509_ALGOR_get0(&algorithm, nullptr, nullptr, TS_MSG_IMPRINT_get_algo(imprint));
    const EVP_MD* md = EVP_get_digestbyobj(algorithm);
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    if (!md || !EVP_Digest(ASN1_STRING_get0_data(signature), size_t(ASN1_STRING_length(signature)), hash, &n, md, nullptr))
        return;
    const ASN1_OCTET_STRING* expected = TS_MSG_IMPRINT_get_msg(imprint);
    if (ASN1_STRING_length(expected) != int(n) || std::memcmp(ASN1_STRING_get0_data(expected), hash, n) != 0)
        return; // 別の署名に対する証明
    Bio content(BIO_new(BIO_s_mem()));
    if (PKCS7_verify(token.get(), nullptr, nullptr, nullptr, content.get(), PKCS7_NOVERIFY) != 1) {
        ERR_clear_error();
        return;
    }
    info.timestamp = timeOf(TS_TST_INFO_get_time(stamp.get()));
    STACK_OF(X509)* signers = PKCS7_get0_signers(token.get(), nullptr, 0);
    if (signers && sk_X509_num(signers) > 0) {
        X509* authority = sk_X509_value(signers, 0);
        info.timestampName = displayName(X509_get_subject_name(authority));
        info.timestampTrusted = (X509_get_extended_key_usage(authority) & XKU_TIMESTAMP) && (X509_get_extension_flags(authority) & EXFLAG_XKUSAGE)
            && trustOf(store, authority, token->d.sign->cert, info.timestamp) == Trust::Trusted;
    }
    sk_X509_free(signers);
}

// 長期保管用に文書へ入れてある、証明書と失効情報（DSS）
struct Evidence {
    std::vector<Ptr<X509_CRL, X509_CRL_free>> crls;
    std::vector<Ptr<OCSP_BASICRESP, OCSP_BASICRESP_free>> ocsps;
};

Evidence readEvidence(const Document& document, STACK_OF(X509)* certs)
{
    fz_context* c = document.ctx();
    Evidence evidence;
    for (const char* name : {"Certs", "CRLs", "OCSPs"}) {
        int count = 0;
        pdf_obj* list = nullptr;
        guard(c, [&] {
            list = pdf_dict_gets(c, pdf_dict_gets(c, pdf_dict_get(c, pdf_trailer(c, document.pdf()), PDF_NAME(Root)), "DSS"), name);
            count = std::min(pdf_array_len(c, list), 200);
        });
        for (int i = 0; i < count; ++i) {
            BufferHandle buffer(c);
            try {
                guard(c, [&] { buffer.ref() = pdf_load_stream(c, pdf_array_get(c, list, i)); });
            } catch (const PdfError&) {
                continue; // 壊れているものは使わない
            }
            const unsigned char* p = buffer->data;
            const long size = long(buffer->len);
            if (*name == 'O') {
                Ptr<OCSP_RESPONSE, OCSP_RESPONSE_free> response(d2i_OCSP_RESPONSE(nullptr, &p, size));
                if (OCSP_BASICRESP* basic = response ? OCSP_response_get1_basic(response.get()) : nullptr)
                    evidence.ocsps.emplace_back(basic);
            } else if (name[1] == 'R') {
                if (X509_CRL* crl = d2i_X509_CRL(nullptr, &p, size))
                    evidence.crls.emplace_back(crl);
            } else if (X509* cert = d2i_X509(nullptr, &p, size)) {
                sk_X509_push(certs, cert);
            }
        }
    }
    ERR_clear_error();
    return evidence;
}

// when より前に、発行元が証明書を取り消していたか。when が 0 なら、いつ取り消したかは問わない
bool isRevoked(const Evidence& evidence, X509* cert, STACK_OF(X509)* certs, int64_t when)
{
    X509* issuer = nullptr;
    for (int i = 0; i < sk_X509_num(certs) && !issuer; ++i)
        if (X509_check_issued(sk_X509_value(certs, i), cert) == X509_V_OK && X509_verify(cert, X509_get0_pubkey(sk_X509_value(certs, i))) == 1)
            issuer = sk_X509_value(certs, i);
    bool revoked = false;
    if (issuer) {
        for (const auto& crl : evidence.crls) {
            X509_REVOKED* entry = nullptr;
            if (X509_CRL_verify(crl.get(), X509_get0_pubkey(issuer)) == 1 && X509_CRL_get0_by_cert(crl.get(), &entry, cert) == 1)
                revoked = revoked || when == 0 || timeOf(X509_REVOKED_get0_revocationDate(entry)) <= when;
        }
        Store own(X509_STORE_new()); // 発行元か、発行元が認めた人の回答だけを受け付ける
        X509_STORE_add_cert(own.get(), issuer);
        X509_STORE_set_flags(own.get(), X509_V_FLAG_PARTIAL_CHAIN | X509_V_FLAG_NO_CHECK_TIME);
        for (const auto& answer : evidence.ocsps) {
            Ptr<OCSP_CERTID, OCSP_CERTID_free> id(OCSP_cert_to_id(nullptr, cert, issuer));
            int status = 0, reason = 0;
            ASN1_GENERALIZEDTIME *at = nullptr, *from = nullptr, *until = nullptr;
            if (OCSP_basic_verify(answer.get(), certs, own.get(), 0) == 1 && OCSP_resp_find_status(answer.get(), id.get(), &status, &reason, &at, &from, &until) == 1
                && status == V_OCSP_CERTSTATUS_REVOKED)
                revoked = revoked || when == 0 || !at || timeOf(at) <= when;
        }
    }
    ERR_clear_error();
    return revoked;
}

void verifyOne(const Document& document, pdf_obj* field, SignatureInfo& info, X509_STORE* store)
{
    fz_context* c = document.ctx();
    std::string filter;
    fz_range ranges[8]{};
    int count = 0;
    int64_t end = 0;
    BufferHandle content(c);
    {
        const char *sub = "", *reason = "", *location = "";
        Handle<fz_stream, fz_drop_stream> stream(c);
        guard(c, [&] {
            pdf_obj* v = pdf_dict_get_inheritable(c, field, PDF_NAME(V));
            sub = pdf_dict_get_name(c, v, PDF_NAME(SubFilter));
            reason = pdf_dict_get_text_string(c, v, PDF_NAME(Reason));
            location = pdf_dict_get_text_string(c, v, PDF_NAME(Location));
            info.time = pdf_dict_get_date(c, v, PDF_NAME(M));
            count = pdf_signature_byte_range(c, document.pdf(), field, nullptr);
            if (count > 0 && count <= 8)
                pdf_signature_byte_range(c, document.pdf(), field, ranges);
            fz_seek(c, document.pdf()->file, 0, SEEK_END);
            end = fz_tell(c, document.pdf()->file);
        });
        filter = sub;
        info.reason = reason;
        info.location = location;
        // 範囲は「先頭から署名の値の前まで」と「署名の値の後から」の 2 つでなければならない
        if (count != 2 || ranges[0].offset != 0 || ranges[1].offset <= int64_t(ranges[0].length) || ranges[1].offset + int64_t(ranges[1].length) > end) {
            info.problem = "署名の範囲が正しくありません";
            return;
        }
        guard(c, [&] {
            stream.ref() = pdf_signature_hash_bytes(c, document.pdf(), field);
            content.ref() = fz_read_all(c, stream.get(), 1 << 20);
        });
    }
    info.coversAll = end - (ranges[1].offset + int64_t(ranges[1].length)) <= 2; // 最後の改行は許す
    const Bytes value = signatureContents(document, field);
    const unsigned char* p = value.data();
    Cms cms(d2i_CMS_ContentInfo(nullptr, &p, long(value.size())));
    if (!cms) {
        info.problem = "対応していない形式の署名です（" + filter + "）";
        ERR_clear_error();
        return;
    }
    STACK_OF(CMS_SignerInfo)* signers = CMS_get0_SignerInfos(cms.get());
    Certs certs(CMS_get1_certs(cms.get()));
    if (!signers || sk_CMS_SignerInfo_num(signers) != 1 || !certs) {
        info.problem = "署名に証明書が入っていません";
        return;
    }
    int verified = 0;
    const Bytes bytes(content->data, content->data + content->len);
    if (filter == "adbe.pkcs7.sha1") { // 古い形式。範囲の SHA-1 に署名している
        Bio inside(BIO_new(BIO_s_mem()));
        verified = CMS_verify(cms.get(), nullptr, nullptr, nullptr, inside.get(), CMS_BINARY | CMS_NO_SIGNER_CERT_VERIFY);
        unsigned char hash[20];
        unsigned int n = 0;
        EVP_Digest(bytes.data(), bytes.size(), hash, &n, EVP_sha1(), nullptr);
        verified = verified == 1 && takeBytes(inside.get()) == Bytes(hash, hash + 20);
    } else if (filter == "adbe.pkcs7.detached" || filter == "ETSI.CAdES.detached") {
        Bio data = bytesBio(bytes);
        verified = CMS_verify(cms.get(), nullptr, nullptr, data.get(), nullptr, CMS_BINARY | CMS_DETACHED | CMS_NO_SIGNER_CERT_VERIFY);
    } else {
        info.problem = "対応していない形式の署名です（" + filter + "）";
        return;
    }
    const unsigned long error = verified == 1 ? 0 : ERR_peek_last_error();
    ERR_clear_error();
    info.checked = true;
    info.intact = verified == 1;
    if (!info.intact && ERR_GET_REASON(error) == CMS_R_UNKNOWN_DIGEST_ALGORITHM) {
        info.checked = false;
        info.problem = "対応していない計算方式の署名です";
    }
    X509* cert = nullptr;
    CMS_SignerInfo* si = sk_CMS_SignerInfo_value(signers, 0);
    for (int i = 0; i < sk_X509_num(certs.get()) && !cert; ++i)
        if (CMS_SignerInfo_cert_cmp(si, sk_X509_value(certs.get(), i)) == 0)
            cert = sk_X509_value(certs.get(), i);
    if (!cert) {
        info.problem = "署名した人の証明書が入っていません";
        return;
    }
    info.signer = infoOf(cert);
    Bio pem(BIO_new(BIO_s_mem()));
    PEM_write_bio_X509(pem.get(), cert);
    const Bytes text = takeBytes(pem.get());
    info.certificate.assign(text.begin(), text.end());
    const Evidence evidence = readEvidence(document, certs.get());
    readTimestamp(si, info, store);
    // 署名した時点で有効だったかは、信頼できる時刻の証明があるときだけ、その時刻で判断する
    const int64_t proven = info.timestampTrusted ? info.timestamp : 0;
    info.trust = isRevoked(evidence, cert, certs.get(), proven) ? Trust::Revoked : trustOf(store, cert, certs.get(), proven ? proven : int64_t(std::time(nullptr)));
}

template <class F>
void eachSignatureField(const Document& document, F f)
{
    fz_context* c = document.ctx();
    for (int i = 0; i < document.pageCount(); ++i) {
        PageHandle page(c);
        pdf_annot* widget = nullptr;
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), i);
            widget = pdf_first_widget(c, page.get());
        });
        while (widget) {
            int type = 0;
            guard(c, [&] { type = pdf_widget_type(c, widget); });
            if (type == PDF_WIDGET_TYPE_SIGNATURE)
                f(i, widget);
            guard(c, [&] { widget = pdf_next_widget(c, widget); });
        }
    }
}

std::string fieldNameOf(fz_context* c, pdf_obj* field)
{
    char* name = nullptr;
    guard(c, [&] { name = pdf_load_field_name(c, field); });
    std::string s = name ? name : "";
    fz_free(c, name);
    return s;
}

} // namespace

IdentityInfo readIdentity(const Bytes& file, const std::string& password) { return infoOf(openIdentity(file, password).cert.get()); }

Bytes createIdentity(const std::string& name, const std::string& organization, const std::string& email, const std::string& password, int years)
{
    Key key(EVP_RSA_gen(3072));
    Cert cert(X509_new());
    if (!key || !cert)
        fail("鍵を作れません");
    X509_set_version(cert.get(), X509_VERSION_3);
    unsigned char serial[16];
    RAND_bytes(serial, sizeof serial);
    serial[0] &= 0x7F;
    Ptr<BIGNUM, BN_free> number(BN_bin2bn(serial, sizeof serial, nullptr));
    BN_to_ASN1_INTEGER(number.get(), X509_get_serialNumber(cert.get()));
    X509_gmtime_adj(X509_getm_notBefore(cert.get()), -60);
    X509_time_adj_ex(X509_getm_notAfter(cert.get()), 365 * years + years / 4, 0, nullptr);
    X509_set_pubkey(cert.get(), key.get());
    // OpenSSL 4 では、証明書の中の名前を直接書き換えられない。別に作ってから入れる
    Ptr<X509_NAME, X509_NAME_free> owner(X509_NAME_new());
    X509_NAME* subject = owner.get();
    const auto put = [&](int nid, const std::string& value) {
        if (!value.empty() && !X509_NAME_add_entry_by_NID(subject, nid, MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(value.data()), int(value.size()), -1, 0))
            fail("証明書に入れられない文字か、長すぎる名前があります");
    };
    put(NID_commonName, name);
    put(NID_organizationName, organization);
    put(NID_pkcs9_emailAddress, email);
    X509_set_subject_name(cert.get(), subject);
    X509_set_issuer_name(cert.get(), subject);
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, cert.get(), cert.get(), nullptr, nullptr, 0);
    const std::pair<int, const char*> extensions[] = {{NID_basic_constraints, "critical,CA:FALSE"},
                                                      {NID_key_usage, "critical,digitalSignature,nonRepudiation"},
                                                      {NID_ext_key_usage, "emailProtection,1.3.6.1.5.5.7.3.36"}, // 文書への署名
                                                      {NID_subject_key_identifier, "hash"}};
    for (const auto& [nid, value] : extensions) {
        Ptr<X509_EXTENSION, X509_EXTENSION_free> e(X509V3_EXT_conf_nid(nullptr, &context, nid, value));
        if (!e)
            fail("証明書を作れません");
        X509_add_ext(cert.get(), e.get(), -1);
    }
    if (!X509_sign(cert.get(), key.get(), EVP_sha256()))
        fail("証明書を作れません");
    P12 p12(PKCS12_create(password.c_str(), name.c_str(), key.get(), cert.get(), nullptr, 0, 0, 100000, 100000, 0));
    if (!p12)
        fail("証明書ファイルを作れません");
    return derOf(p12.get(), i2d_PKCS12);
}

void signDocument(const Document& document, const fs::path& output, const SignRequest& request)
{
    const Identity identity = openIdentity(request.identity, request.password);
    if (const IdentityInfo info = infoOf(identity.cert.get()); info.until < int64_t(std::time(nullptr)))
        fail("この証明書は、期限が切れています");
    const fs::path temp = output.parent_path() / (".pagiseal-" + std::to_string(std::random_device{}()) + ".tmp");
    std::error_code ec;
    try {
        document.writeCopy(temp);
        Signer signer;
        signer.base.keep = [](fz_context*, pdf_pkcs7_signer* s) { return s; };
        signer.base.drop = [](fz_context*, pdf_pkcs7_signer*) {};
        signer.base.get_signing_name = [](fz_context*, pdf_pkcs7_signer*) -> pdf_pkcs7_distinguished_name* { return nullptr; };
        signer.base.max_digest_size = [](fz_context*, pdf_pkcs7_signer*) { return kSignatureSpace; };
        signer.base.create_digest = createDigest;
        signer.request = &request;
        signer.identity = &identity;
        int fieldId = 0;
        {
            Document work(document.context(), temp, document.password());
            fz_context* c = work.ctx();
            work.operation("Sign", [&] {
                PageHandle page(c);
                fz_matrix matrix;
                loadPage(work, request.page, page, &matrix);
                pdf_annot* widget = nullptr;
                fz_rect area = request.area;
                guard(c, [&] {
                    if (request.field) {
                        widget = findWidgetById(c, page.get(), request.field);
                        area = pdf_bound_widget(c, widget);
                    } else {
                        char name[64];
                        pdf_create_field_name(c, work.pdf(), "Signature", name, sizeof name);
                        widget = pdf_create_signature_widget(c, page.get(), name);
                        pdf_drop_annot(c, widget); // ページが持っている
                    }
                    pdf_obj* obj = pdf_annot_obj(c, widget);
                    if (!request.field)
                        pdf_dict_put_rect(c, obj, PDF_NAME(Rect), fz_is_empty_rect(area) ? fz_rect{0, 0, 0, 0} : fz_transform_rect(area, fz_invert_matrix(matrix)));
                    pdf_dict_put_int(c, obj, PDF_NAME(F), PDF_ANNOT_IS_PRINT | PDF_ANNOT_IS_LOCKED);
                    fieldId = pdf_to_num(c, obj);
                    if (!fz_is_empty_rect(area) && request.look.width > 0) {
                        const Placement p = place(request.look.width, request.look.height, {(area.x0 + area.x1) / 2, (area.y0 + area.y1) / 2}, 0, matrix);
                        writeAppearance(c, work.pdf(), widget, nullptr, request.look, p.form);
                    }
                    pdf_obj* form = pdf_dict_getp(c, pdf_trailer(c, work.pdf()), "Root/AcroForm");
                    pdf_dict_put_int(c, form, PDF_NAME(SigFlags), 3);
                    pdf_dict_dels(c, form, "NeedAppearances");
                    // pdf_signature_set_value と同じ形を、PAdES の種類で作る。Filter を Contents の次に置くのは、
                    // MuPDF が保存のときに、この並びを目印に署名の範囲を決めるため
                    pdf_obj* v = pdf_new_dict(c, work.pdf(), 8);
                    pdf_dict_put_drop(c, obj, PDF_NAME(V), pdf_add_object_drop(c, work.pdf(), v));
                    v = pdf_dict_get(c, obj, PDF_NAME(V));
                    pdf_dict_put_array(c, v, PDF_NAME(ByteRange), 4);
                    char* space = static_cast<char*>(fz_calloc(c, kSignatureSpace, 1));
                    fz_try(c) pdf_dict_put_string(c, v, PDF_NAME(Contents), space, kSignatureSpace);
                    fz_always(c) fz_free(c, space);
                    fz_catch(c) fz_rethrow(c);
                    pdf_dict_put(c, v, PDF_NAME(Filter), PDF_NAME(Adobe_PPKLite));
                    pdf_dict_put_name(c, v, PDF_NAME(SubFilter), "ETSI.CAdES.detached");
                    pdf_dict_put(c, v, PDF_NAME(Type), PDF_NAME(Sig));
                    pdf_dict_put_date(c, v, PDF_NAME(M), int64_t(std::time(nullptr)));
                    if (!request.name.empty())
                        pdf_dict_put_text_string(c, v, PDF_NAME(Name), request.name.c_str());
                    if (!request.reason.empty())
                        pdf_dict_put_text_string(c, v, PDF_NAME(Reason), request.reason.c_str());
                    if (!request.location.empty())
                        pdf_dict_put_text_string(c, v, PDF_NAME(Location), request.location.c_str());
                    // この後に内容を変えると、別の版として書かれ、署名の範囲がずれる。必ず最後に呼ぶ
                    pdf_xref_store_unsaved_signature(c, work.pdf(), obj, &signer.base);
                });
            });
            saveIncrement(work, temp);
        }
        if (request.validationData) {
            Document work(document.context(), temp, document.password());
            Bytes contents;
            eachSignatureField(work, [&](int, pdf_annot* widget) {
                pdf_obj* obj = pdf_annot_obj(work.ctx(), widget);
                if (pdf_to_num(work.ctx(), obj) == fieldId)
                    contents = signatureContents(work, obj);
            });
            addValidationData(work, contents, request.http);
            saveIncrement(work, temp);
        }
        // 書いたものを確かめてから、名前を変える
        const Document check(document.context(), temp, document.password());
        bool good = false;
        for (const SignatureInfo& s : verifySignatures(check, {}))
            good = good || (s.field == fieldId && s.intact && (s.coversAll || request.validationData));
        if (!good)
            fail("書いた署名の検査に失敗しました");
        fs::rename(temp, output);
    } catch (...) {
        fs::remove(temp, ec);
        throw;
    }
}

std::vector<SignatureInfo> verifySignatures(const Document& document, const std::vector<std::string>& trusted)
{
    std::vector<SignatureInfo> all;
    fz_context* c = document.ctx();
    const Store store = trustStore(trusted);
    eachSignatureField(document, [&](int page, pdf_annot* widget) {
        pdf_obj* field = nullptr;
        int isSigned = 0, id = 0;
        guard(c, [&] {
            field = pdf_annot_obj(c, widget);
            id = pdf_to_num(c, field);
            isSigned = pdf_signature_is_signed(c, document.pdf(), field);
        });
        if (!isSigned)
            return;
        SignatureInfo info;
        info.page = page;
        info.field = id;
        info.fieldName = fieldNameOf(c, field);
        try {
            verifyOne(document, field, info, store.get());
            if (!info.coversAll && info.intact) {
                int changes = 1;
                guard(c, [&] { changes = pdf_validate_signature(c, document.pdf(), field); });
                info.allowedChanges = changes == 0;
            }
        } catch (const std::exception& e) {
            info.checked = info.intact = false;
            info.problem = e.what();
        }
        all.push_back(std::move(info));
    });
    return all;
}

std::vector<SignaturePlace> emptySignatureFields(const Document& document)
{
    std::vector<SignaturePlace> places;
    fz_context* c = document.ctx();
    eachSignatureField(document, [&](int page, pdf_annot* widget) {
        SignaturePlace place;
        place.page = page;
        int isSigned = 0;
        guard(c, [&] {
            pdf_obj* field = pdf_annot_obj(c, widget);
            place.field = pdf_to_num(c, field);
            place.area = pdf_bound_widget(c, widget);
            isSigned = pdf_signature_is_signed(c, document.pdf(), field);
        });
        if (isSigned)
            return;
        place.name = fieldNameOf(c, pdf_annot_obj(c, widget));
        places.push_back(std::move(place));
    });
    return places;
}

} // namespace pagiseal::pdf
