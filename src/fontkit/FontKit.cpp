#include "fontkit/FontKit.h"

#include <hb-ot.h>
#include <hb-subset.h>
#include <hb.h>

#include <cstdlib>
#include <cstring>
#include <initializer_list>

struct PgsFont {
    hb_face_t* face = nullptr;
    hb_font_t* font = nullptr;
    hb_map_t* vertical = nullptr; // 横書きの字形 → 縦書きの字形
    float weight = 400;
    bool variable = false;
};

namespace {

constexpr hb_tag_t kWeight = HB_TAG('w', 'g', 'h', 't');

// 表の中の値。範囲の外なら 0
struct Table {
    Table(hb_face_t* face, hb_tag_t tag) : blob(hb_face_reference_table(face, tag)) { data = reinterpret_cast<const unsigned char*>(hb_blob_get_data(blob, &size)); }
    ~Table() { hb_blob_destroy(blob); }
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;
    unsigned u16(unsigned at) const { return at + 2 <= size ? unsigned(data[at] << 8 | data[at + 1]) : 0; }
    int s16(unsigned at) const { return static_cast<short>(u16(at)); }
    hb_blob_t* blob;
    const unsigned char* data = nullptr;
    unsigned size = 0;
};

// 縦書きの字形への置き換え（vert と vrt2）を、あらかじめ調べておく
void loadVertical(PgsFont* f)
{
    f->vertical = hb_map_create();
    hb_set_t* lookups = hb_set_create();
    const hb_tag_t features[] = {HB_TAG('v', 'e', 'r', 't'), HB_TAG('v', 'r', 't', '2'), HB_TAG_NONE};
    hb_ot_layout_collect_lookups(f->face, HB_OT_TAG_GSUB, nullptr, nullptr, features, lookups);
    for (hb_codepoint_t lookup = HB_SET_VALUE_INVALID; hb_set_next(lookups, &lookup);) {
        hb_set_t* inputs = hb_set_create();
        hb_ot_layout_lookup_collect_glyphs(f->face, HB_OT_TAG_GSUB, lookup, nullptr, inputs, nullptr, nullptr);
        for (hb_codepoint_t glyph = HB_SET_VALUE_INVALID; hb_set_next(inputs, &glyph);) {
            unsigned count = 1;
            hb_codepoint_t other = 0;
            if (hb_ot_layout_lookup_get_glyph_alternates(f->face, lookup, glyph, 0, &count, &other) > 0 && count > 0 && !hb_map_has(f->vertical, glyph))
                hb_map_set(f->vertical, glyph, other);
        }
        hb_set_destroy(inputs);
    }
    hb_set_destroy(lookups);
}

} // namespace

PgsFont* pgs_font_open(const unsigned char* data, size_t size, unsigned index, float weight)
{
    if (!data || size > 0x7FFFFFFF)
        return nullptr;
    hb_blob_t* blob = hb_blob_create_or_fail(reinterpret_cast<const char*>(data), unsigned(size), HB_MEMORY_MODE_DUPLICATE, nullptr, nullptr);
    if (!blob)
        return nullptr;
    hb_face_t* face = index < hb_face_count(blob) ? hb_face_create_or_fail(blob, index) : nullptr;
    hb_blob_destroy(blob);
    if (!face || hb_face_get_glyph_count(face) == 0) {
        hb_face_destroy(face);
        return nullptr;
    }
    auto* f = new PgsFont;
    f->face = face;
    f->font = hb_font_create(face);
    const int em = int(hb_face_get_upem(face));
    hb_font_set_scale(f->font, em, em);
    f->variable = hb_ot_var_has_data(face);
    if (f->variable) {
        hb_ot_var_axis_info_t axis;
        f->weight = weight > 0 ? weight : 400;
        if (hb_ot_var_find_axis_info(face, kWeight, &axis))
            f->weight = f->weight < axis.min_value ? axis.min_value : f->weight > axis.max_value ? axis.max_value : f->weight;
        const hb_variation_t set{kWeight, f->weight};
        hb_font_set_variations(f->font, &set, 1);
    }
    return f;
}

void pgs_font_close(PgsFont* f)
{
    if (!f)
        return;
    hb_map_destroy(f->vertical);
    hb_font_destroy(f->font);
    hb_face_destroy(f->face);
    delete f;
}

int pgs_font_variable(PgsFont* f) { return f->variable; }

void pgs_font_metrics(PgsFont* f, PgsMetrics* out)
{
    *out = {};
    const float em = float(hb_face_get_upem(f->face));
    const Table head(f->face, HB_TAG('h', 'e', 'a', 'd')), hhea(f->face, HB_TAG('h', 'h', 'e', 'a')), os2(f->face, HB_TAG('O', 'S', '/', '2')),
        post(f->face, HB_TAG('p', 'o', 's', 't'));
    out->ascent = float(os2.size >= 72 ? os2.s16(68) : hhea.s16(4)) / em;
    out->descent = float(os2.size >= 72 ? os2.s16(70) : hhea.s16(6)) / em;
    out->capHeight = os2.u16(0) >= 2 && os2.size >= 90 && os2.s16(88) > 0 ? float(os2.s16(88)) / em : out->ascent * 0.85f;
    out->x0 = float(head.s16(36)) / em;
    out->y0 = float(head.s16(38)) / em;
    out->x1 = float(head.s16(40)) / em;
    out->y1 = float(head.s16(42)) / em;
    out->italicAngle = float(post.s16(4));
    out->weight = f->variable ? int(f->weight) : int(os2.u16(4));
    out->fsType = os2.u16(8);
    const unsigned family = os2.size > 33 ? os2.data[32] : 0, serif = os2.size > 33 ? os2.data[33] : 0;
    out->serif = family == 2 && serif >= 2 && serif <= 10;
    out->glyphs = hb_face_get_glyph_count(f->face);
}

size_t pgs_font_name(PgsFont* f, unsigned id, const char* language, char* out, size_t size)
{
    unsigned length = unsigned(size);
    // 指定した言語の名前がなければ 0（hb は別の言語の名前を返すことがあるので、先に一覧を見る）
    const hb_language_t wanted = hb_language_from_string(language, -1);
    unsigned count = 0;
    const hb_ot_name_entry_t* entries = hb_ot_name_list_names(f->face, &count);
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].name_id == id && hb_language_matches(wanted, entries[i].language)) {
            hb_ot_name_get_utf8(f->face, id, entries[i].language, &length, out);
            return length;
        }
    return 0;
}

unsigned pgs_font_glyph(PgsFont* f, unsigned unicode)
{
    hb_codepoint_t glyph = 0;
    return hb_font_get_nominal_glyph(f->font, unicode, &glyph) ? glyph : 0;
}

unsigned pgs_font_vertical(PgsFont* f, unsigned glyph)
{
    if (!f->vertical)
        loadVertical(f);
    return hb_map_has(f->vertical, glyph) ? hb_map_get(f->vertical, glyph) : glyph;
}

float pgs_font_advance(PgsFont* f, unsigned glyph) { return float(hb_font_get_glyph_h_advance(f->font, glyph)) / float(hb_face_get_upem(f->face)); }

int pgs_font_subset(PgsFont* f, const unsigned* glyphs, size_t count, unsigned char** out, size_t* outSize)
{
    hb_subset_input_t* input = hb_subset_input_create_or_fail();
    if (!input)
        return 0;
    hb_subset_input_set_flags(input, HB_SUBSET_FLAGS_RETAIN_GIDS | HB_SUBSET_FLAGS_NOTDEF_OUTLINE | HB_SUBSET_FLAGS_NO_LAYOUT_CLOSURE | HB_SUBSET_FLAGS_DOWNGRADE_CFF2);
    hb_set_t* keep = hb_subset_input_glyph_set(input);
    hb_set_add(keep, 0);
    for (size_t i = 0; i < count; ++i)
        hb_set_add(keep, glyphs[i]);
    // PDF の表示に使わない表は入れない
    hb_set_t* drop = hb_subset_input_set(input, HB_SUBSET_SETS_DROP_TABLE_TAG);
    for (const char* tag : {"GSUB", "GPOS", "GDEF", "BASE", "JSTF", "DSIG", "EBDT", "EBLC", "EBSC", "VORG", "vhea", "vmtx", "kern", "name", "post", "gasp", "STAT", "meta", "VDMX", "hdmx", "LTSH", "PCLT", "MERG", "cmap"})
        hb_set_add(drop, HB_TAG(tag[0], tag[1], tag[2], tag[3]));
    if (f->variable) {
        hb_subset_input_pin_all_axes_to_default(input, f->face);
        hb_subset_input_pin_axis_location(input, f->face, kWeight, f->weight);
    }
    hb_face_t* subset = hb_subset_or_fail(f->face, input);
    hb_subset_input_destroy(input);
    if (!subset)
        return 0;
    hb_blob_t* blob = hb_face_reference_blob(subset);
    unsigned length = 0;
    const char* data = hb_blob_get_data(blob, &length);
    *out = static_cast<unsigned char*>(length ? std::malloc(length) : nullptr);
    if (*out) {
        std::memcpy(*out, data, length);
        *outSize = length;
    }
    hb_blob_destroy(blob);
    hb_face_destroy(subset);
    return *out != nullptr;
}

void pgs_free(void* data) { std::free(data); }
