#pragma once

#include "core/pdf/Context.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <vector>

namespace pagiseal::pdf {

// RGB 8 ビットの画像（1 行は width * 3 バイト）
struct Image {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgb;
};

// ページの大きさ（回転を反映した後の幅と高さ、pt）
struct PageSize {
    float width = 0;
    float height = 0;
    bool operator==(const PageSize&) const = default;
};

// しおりの 1 項目。入れ子は level で表す（0 が一番上）
struct OutlineItem {
    std::string title;
    int level = 0;
    int page = -1; // 行き先がないときは -1
    float y = 0;
    bool open = false;
    std::string uri; // 外部の行き先
    bool operator==(const OutlineItem&) const = default;
};

// リンク。page が -1 のときは uri が外部の行き先
struct Link {
    fz_rect area{};
    int page = -1;
    float y = 0;
    std::string uri;
    int index = 0; // ページの中での番号
};

// ページの 1 文字。座標はページの左上が原点（pt）
struct TextChar {
    char32_t code = 0;
    fz_quad quad{};
    bool lineEnd = false; // 行の最後の文字
    bool blockEnd = false; // 段落（文字のまとまり）の最後の文字
    bool vertical = false; // 縦書きの行にある
};

// 描画する範囲。scale は 1 pt あたりの画素数、rotation は 0・90・180・270（時計回り）
struct RenderArea {
    float scale = 1;
    int rotation = 0;
    int x = 0, y = 0, width = 0, height = 0;
};

// 別のスレッドから、実行中の描画を打ち切る
class Cancel {
public:
    void request() { std::atomic_ref<int>(m_cookie.abort).store(1); }
    void reset() { m_cookie = {}; }
    bool requested() { return std::atomic_ref<int>(m_cookie.abort).load() != 0; }
    fz_cookie* cookie() { return &m_cookie; }

private:
    fz_cookie m_cookie{};
};

// パスワードが必要、または違う
class PasswordError : public PdfError {
public:
    using PdfError::PdfError;
};

// 1 つの PDF。同時に使えるのは 1 つのスレッドだけ。
struct SaveOptions {
    enum class Security { Keep, Remove, Protect } security = Security::Keep;
    std::string userPassword;  // 開くときに必要（空なら誰でも開ける）
    std::string ownerPassword; // 制限を外すときに必要
    bool allowPrint = true, allowCopy = true, allowEdit = true, allowMarks = true;
    int imageDpi = 0;     // 0 なら画像を変えない。それ以外は、この細かさまで落とす
    int imageQuality = 0; // JPEG の品質（1〜100）
    bool subsetFonts = false;
    bool strong = false;  // 高圧縮：可逆圧縮の画像も JPEG にし、縮小版などの控えを除く
    bool web = false;     // Web 用に最適化する（最初のページから順に読み込める並び）。パスワードとは一緒に使えない
};

class Document {
public:
    Document(Context& context, const std::filesystem::path& path, const std::string& password = {});
    explicit Document(Context& context); // ページのない新しい文書
    ~Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    int pageCount() const;
    std::string pageText(int page) const;
    Image render(int page, float dpi) const;
    void renderToPng(int page, float dpi, const std::filesystem::path& path) const;

    std::vector<PageSize> pageSizes() const;
    std::vector<int> pageIds() const; // ページのオブジェクト番号。並べ替えや差し替えを見分けるため
    std::vector<OutlineItem> outline() const;
    std::vector<Link> links(int page) const;
    std::vector<TextChar> textChars(int page) const;

    // ページの一部を RGB 8 ビットで描く。rgb は stride * height バイト。打ち切られたら false
    bool renderArea(int page, const RenderArea& area, unsigned char* rgb, int stride, Cancel* cancel = nullptr) const;
    // 内容を変えたら呼ぶ（描画用の控えを捨てる）
    void contentChanged() { m_drawings.clear(); }

    // 変更を 1 つの操作にまとめる。change が例外を投げたら、すべて取り消してから投げ直す
    void operation(const char* name, const std::function<void()>& change);
    int historyPosition() const; // 今までに行った操作の数（元に戻すと減る）

    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();

    // 一時ファイルに書き、開き直して検査してから置き換える。
    // 署名済みの PDF は、署名を無効にしないよう、元の内容を変えずに変更分だけを後ろに足す。
    void saveAs(const std::filesystem::path& path) const;
    // 印刷や復元のために、今の内容の写しを書き出す。署名の有効性は保たれない
    void writeCopy(const std::filesystem::path& path) const;
    // 設定を変えた写しを、別のファイルに書き出す。この文書は変わらない
    void exportTo(const std::filesystem::path& path, const SaveOptions& options) const;
    bool hasSignature() const;
    bool isEncrypted() const;
    bool wasRepaired() const { return m_repaired; } // 壊れていたため、直して開いた

    fz_context* ctx() const { return m_context.get(); }
    pdf_document* pdf() const { return m_doc; }
    Context& context() const { return m_context; }
    const std::string& password() const { return m_password; }

private:
    void authenticate();
    void rebuild();
    void writeSnapshot(const std::filesystem::path& output) const;
    void write(const std::filesystem::path& output, const std::filesystem::path& workFolder, const SaveOptions& options = {}) const;

    // 一度読んだページの描画命令の控え。拡大やスクロールのたびに PDF を読み直さずに済む
    struct Drawing {
        int page;
        PageSize size;
        std::shared_ptr<fz_display_list> list;
    };
    const Drawing& drawing(int page) const;

    Context& m_context;
    pdf_document* m_doc = nullptr;
    std::string m_password;
    bool m_repaired = false;
    bool m_created = false; // ファイルから開いたのではなく、新しく作った
    mutable std::list<Drawing> m_drawings; // 新しく使った順
};

std::string toUtf8(const std::filesystem::path& path);

} // namespace pagiseal::pdf
