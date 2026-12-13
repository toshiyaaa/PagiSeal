// フォントのファイルから、使う文字だけを取り出す。HarfBuzz を使う。
// MuPDF の中にも HarfBuzz があり、同じ名前がぶつかるため、別の DLL にして C の関数だけを出す
#pragma once

#include <stddef.h>

#ifdef _WIN32
#  ifdef PAGISEAL_FONTKIT_BUILD
#    define PGS_API __declspec(dllexport)
#  else
#    define PGS_API __declspec(dllimport)
#  endif
#else
#  define PGS_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PgsFont PgsFont;

// 長さは、文字の大きさを 1 としたときの値
typedef struct {
    float ascent, descent, capHeight;
    float x0, y0, x1, y1; // すべての字形を囲む枠
    float italicAngle;
    int weight;
    int serif;
    unsigned fsType; // 埋め込みの許可（OS/2 テーブルの値）
    unsigned glyphs; // 字形の数
} PgsMetrics;

// data は写しを取る。weight は可変フォントの太さ（0 なら 400）。読めなければ NULL
PGS_API PgsFont* pgs_font_open(const unsigned char* data, size_t size, unsigned index, float weight);
PGS_API void pgs_font_close(PgsFont* font);
PGS_API void pgs_font_metrics(PgsFont* font, PgsMetrics* out);
PGS_API int pgs_font_variable(PgsFont* font);
PGS_API size_t pgs_font_name(PgsFont* font, unsigned id, const char* language, char* out, size_t size); // UTF-8。なければ 0
PGS_API unsigned pgs_font_glyph(PgsFont* font, unsigned unicode); // なければ 0
PGS_API unsigned pgs_font_vertical(PgsFont* font, unsigned glyph); // 縦書き用の字形。なければ同じ番号
PGS_API float pgs_font_advance(PgsFont* font, unsigned glyph);
// 番号を変えずに、指定した字形だけのフォントを作る。成功したら 1。out は pgs_free で捨てる
PGS_API int pgs_font_subset(PgsFont* font, const unsigned* glyphs, size_t count, unsigned char** out, size_t* outSize);
PGS_API void pgs_free(void* data);

#ifdef __cplusplus
}
#endif
