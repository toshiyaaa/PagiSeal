#pragma once

#include "core/pdf/Guard.h"

#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct PgsFont;

namespace pagiseal::pdf {

// 使うフォント。.ttc は 1 つのファイルに複数の書体が入っているので、番号も要る
struct FontFile {
    FontFile() = default;
    FontFile(std::filesystem::path file, int number = 0, int thickness = 0) : path(std::move(file)), index(number), weight(thickness) {}
    bool empty() const { return path.empty(); }
    bool operator==(const FontFile&) const = default;

    std::filesystem::path path;
    int index = 0;
    int weight = 0; // 可変フォントの太さ。0 なら 400
};

// 文書に足すフォント。使った文字だけを入れる
class AddedFont {
public:
    explicit AddedFont(const FontFile& file); // 読めない、または PDF に入れることが許されていなければ、例外を投げる
    ~AddedFont();
    AddedFont(const AddedFont&) = delete;
    AddedFont& operator=(const AddedFont&) = delete;

    // PDF に書く 2 バイトの番号。文字がなければ 0。使った文字として覚える
    int encode(int unicode, bool vertical = false);
    float width(int code) const; // 大きさ 1 のときの横幅

    // 覚えた文字だけを入れたフォントを、文書に足す。vertical なら縦書き用。呼んだ側が ObjHandle で受け取る
    void add(fz_context* ctx, pdf_document* doc, bool vertical, ObjHandle& out);

private:
    struct Use {
        unsigned glyph;
        int unicode;
    };
    std::unique_ptr<PgsFont, void (*)(PgsFont*)> m_font;
    std::map<int, Use> m_used;       // 番号 → 字形と文字
    std::vector<unsigned> m_charset; // CID で番号を付けた CFF の、字形 → CID
    bool m_cff = false, m_cidKeyed = false;
};

// 埋め込みが許されているか（OS/2 の fsType）。編集した文書に入れるので、「表示と印刷だけ」は使えない
constexpr bool mayEmbed(unsigned fsType) { return (fsType & 0xF) == 0 || (fsType & 0x8) != 0; }

} // namespace pagiseal::pdf
