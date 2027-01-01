#pragma once

#include "core/pdf/Marks.h"

#include <functional>
#include <string>
#include <vector>

namespace pagiseal::pdf {

// ページ番号はすべて 0 から。どれも 1 回で元に戻せる

// order の順にページを並べ直す。order に出てこないページは消え、2 回出てくるページは複製になる。
// 消したページの内容は、保存したファイルに残らない
void arrangePages(Document& document, const std::vector<int>& order);
void deletePages(Document& document, const std::vector<int>& pages);
void rotatePages(Document& document, const std::vector<int>& pages, int degrees); // 時計回り
enum class Ruling { None, Across, Down, Grid }; // 紙の線：なし・横の線・縦の線・方眼
void insertBlankPage(Document& document, int at, PageSize size, Ruling ruling = Ruling::None);
// 画像（PNG・JPEG など）を 1 ページにする。sheet が空なら、画像の大きさのページにする
void insertImagePage(Document& document, int at, const std::vector<unsigned char>& file, PageSize sheet);
// ほかの PDF のページを at の位置に入れる。入力済みのフォームは紙面に焼き付ける（source が変わる）。
// title があれば、その名前のしおりを作り、元のしおりを下に入れる
void insertPages(Document& document, int at, Document& source, const std::vector<int>& pages, const std::string& title);
// 見える範囲を、四辺から margins（pt、画面で見た向き）だけ狭める。隠れるだけで、内容は残る
struct Margins {
    float left = 0, top = 0, right = 0, bottom = 0;
};
void cropPages(Document& document, const std::vector<int>& pages, const Margins& margins);
// 用紙の大きさを変える。fit なら内容も合わせて拡大・縮小し、そうでなければ中央に置く
void resizePages(Document& document, const std::vector<int>& pages, PageSize size, bool fit);
void uncropPages(Document& document, const std::vector<int>& pages);

// しおりをすべて置き換える
void setOutline(Document& document, const std::vector<OutlineItem>& items);

// pages だけの PDF を作る。この文書は変わらない
void extractPages(const Document& document, const std::vector<int>& pages, const std::filesystem::path& path);
// 複数に分ける。進み具合を知らせ、progress が false を返したら中止する
void splitDocument(const Document& document, const std::vector<std::vector<int>>& parts,
                   const std::vector<std::filesystem::path>& paths, const std::function<bool(int)>& progress);

struct Properties {
    std::string title, author, subject, keywords;
    std::string creator, producer, created, modified, version; // 読むだけ
};
Properties properties(const Document& document);
void setProperties(Document& document, const Properties& properties);

} // namespace pagiseal::pdf
