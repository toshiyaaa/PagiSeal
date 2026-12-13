#pragma once

#include "core/pdf/Document.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pagiseal::pdf {

// 注釈の見た目。座標は左下が原点（pt）。
// content は PDF の描画命令で、透明度は /G0 gs、画像は /I0 Do、/I1 Do … で使える
struct Appearance {
    float width = 0;
    float height = 0;
    std::string content;
    float opacity = 1;
    bool multiply = false;                         // 下の文字が透けて見える塗り（ハイライト）
    std::vector<std::vector<unsigned char>> images; // PNG か JPEG のファイルの中身
};

enum class MarkType { Stamp, Text, Note, Highlight, Underline, StrikeOut, Ink, Line, Rectangle, Ellipse, Redact, Polygon, PolyLine, Other };

// 注釈 1 つの内容。座標はページの左上が原点で、画面で見た向き（pt）
struct Mark {
    MarkType type = MarkType::Other;
    fz_point center{};
    float angle = 0; // 時計回り（度）
    Appearance look;
    std::string contents; // 検索や一覧に使う文字
    std::string author;
    std::string data; // あとで編集するための情報（PagiSeal だけが使う）
    uint32_t color = 0xD2301F;
    float lineWidth = 1;
    std::vector<fz_quad> quads;                 // ハイライト・下線・取り消し線
    std::vector<std::vector<fz_point>> strokes; // 手書き。直線は 2 点、多角形は頂点、吹き出し（Text）は線の先から順に 2〜3 点
    bool arrow = false;
    bool dimension = false; // 長さや面積を測った図形（値は contents）
};

// すでにある注釈
struct MarkInfo {
    int id = 0; // オブジェクト番号
    MarkType type = MarkType::Other;
    fz_rect area{};
    std::string contents;
    std::string author;
    std::string data;
    int64_t modified = 0;
    bool locked = false;
    int replyTo = 0; // 返信の相手の id
};

// 変更はどれも 1 つの操作として、元に戻せる。失敗したら文書は変わらない
int addMark(Document& document, int page, const Mark& mark);
void updateMark(Document& document, int page, int id, const Mark& mark);
void moveMark(Document& document, int page, int id, float dx, float dy);
void setMarkContents(Document& document, int page, int id, const std::string& contents);
void deleteMark(Document& document, int page, int id); // 返信も一緒に消える
int addReply(Document& document, int page, int id, const std::string& contents, const std::string& author);
// 同じ大きさの白いページに、注釈だけを写した PDF を作る
void exportMarks(const Document& document, const std::filesystem::path& path);
// source の注釈を、同じ番号のページに取り込む。入れた数を返す。同じものが既にあれば飛ばす
int importMarks(Document& document, const Document& source);
std::vector<MarkInfo> listMarks(const Document& document, int page);
// 注釈を、編集できないページの一部にする（page が -1 なら全ページ）
void flattenMarks(Document& document, int page);
// フォームの欄だけを紙面の一部にする
void flattenWidgets(Document& document, int page);
// 1 つの図形を、はじめから紙面の一部として描く（ページ番号・透かし）。behind なら元の内容の下に描く
void drawOnPage(Document& document, int page, const Mark& mark, bool behind);

} // namespace pagiseal::pdf
