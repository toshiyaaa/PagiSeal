#include "core/pdf/FontEmbed.h"

#include "fontkit/FontKit.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace pagiseal::pdf {

namespace {

[[noreturn]] void fail(const char* message) { throw PdfError(FZ_ERROR_ARGUMENT, message); }

std::vector<unsigned char> readAll(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.empty())
        fail("フォントのファイルを読めません");
    return data;
}

// 範囲を外れた読み出しは、0 を返す
class Bytes {
public:
    Bytes(const unsigned char* data, size_t size) : m_data(data), m_size(size) {}
    size_t size() const { return m_size; }
    const unsigned char* data() const { return m_data; }
    unsigned at(size_t i, int bytes = 1) const
    {
        unsigned v = 0;
        for (int b = 0; b < bytes; ++b)
            v = v << 8 | (i + size_t(b) < m_size ? m_data[i + size_t(b)] : 0u);
        return v;
    }
    Bytes part(size_t from, size_t count) const { return from > m_size ? Bytes(nullptr, 0) : Bytes(m_data + from, std::min(count, m_size - from)); }

private:
    const unsigned char* m_data;
    size_t m_size;
};

Bytes tableOf(const Bytes& file, unsigned index, const char* tag)
{
    size_t base = 0;
    if (file.at(0, 4) == 0x74746366) // ttcf
        base = file.at(12 + 4 * size_t(index), 4);
    const unsigned count = file.at(base + 4, 2);
    const unsigned wanted = unsigned(tag[0]) << 24 | unsigned(tag[1]) << 16 | unsigned(tag[2]) << 8 | unsigned(tag[3]);
    for (size_t i = 0; i < count; ++i)
        if (file.at(base + 12 + 16 * i, 4) == wanted)
            return file.part(file.at(base + 12 + 16 * i + 8, 4), file.at(base + 12 + 16 * i + 12, 4));
    return {nullptr, 0};
}

// CFF の中の、字形 → CID の表。CID で番号を付けたフォントでなければ、空を返す
std::vector<unsigned> cidCharset(const Bytes& cff, unsigned glyphs)
{
    const auto skipIndex = [&](size_t at) {
        const size_t count = cff.at(at, 2);
        if (count == 0)
            return at + 2;
        const int size = int(std::clamp(cff.at(at + 2), 1u, 4u));
        return at + 2 + (count + 1) * size_t(size) + cff.at(at + 3 + count * size_t(size), size);
    };
    const size_t top = skipIndex(cff.at(2)); // Name INDEX の次が Top DICT INDEX
    if (cff.at(top, 2) == 0)
        return {};
    const int size = int(std::clamp(cff.at(top + 2), 1u, 4u));
    const size_t begin = top + 2 + 2 * size_t(size) + cff.at(top + 3, size), end = top + 2 + 2 * size_t(size) + cff.at(top + 3 + size_t(size), size);
    double operand = 0;
    size_t charset = 0;
    bool keyed = false;
    for (size_t i = begin; i < end && i < cff.size();) {
        const unsigned b = cff.at(i);
        if (b == 12) {
            keyed |= cff.at(i + 1) == 30; // ROS
            i += 2;
        } else if (b <= 21) {
            if (b == 15)
                charset = size_t(std::max(0.0, operand));
            ++i;
        } else if (b == 28) {
            operand = static_cast<short>(cff.at(i + 1, 2));
            i += 3;
        } else if (b == 29) {
            operand = static_cast<int>(cff.at(i + 1, 4));
            i += 5;
        } else if (b == 30) {
            for (++i; i < end && (cff.at(i) & 15) != 15 && cff.at(i) >> 4 != 15; ++i) {}
            ++i;
        } else if (b >= 247 && b <= 254) {
            operand = b < 251 ? double((b - 247) * 256 + cff.at(i + 1) + 108) : -double((b - 251) * 256 + cff.at(i + 1) + 108);
            i += 2;
        } else {
            operand = double(b) - 139;
            ++i;
        }
    }
    if (!keyed)
        return {};
    std::vector<unsigned> cids{0};
    if (charset <= 2) // 決まった表。CID のフォントでは、番号がそのまま CID になる
        for (unsigned i = 1; i < glyphs; ++i)
            cids.push_back(i);
    const unsigned format = cff.at(charset);
    for (size_t at = charset + 1; cids.size() < glyphs && at < cff.size();) {
        const unsigned first = cff.at(at, 2);
        at += 2;
        unsigned left = 0;
        if (format > 0) {
            left = cff.at(at, format == 1 ? 1 : 2);
            at += format == 1 ? 1 : 2;
        }
        for (unsigned i = 0; i <= left && cids.size() < glyphs; ++i)
            cids.push_back(first + i);
    }
    return cids;
}

std::string asciiName(PgsFont* font, const PgsMetrics& metrics)
{
    char buffer[200] = "";
    if (!pgs_font_name(font, 6, "en", buffer, sizeof buffer))
        pgs_font_name(font, 4, "en", buffer, sizeof buffer);
    std::string name;
    for (const char* p = buffer; *p; ++p)
        if (std::isalnum(static_cast<unsigned char>(*p)) || *p == '-' || *p == '_')
            name += *p;
    if (name.empty())
        name = "Font";
    if (pgs_font_variable(font)) { // 名前に付いている太さを、実際の太さに直す
        static constexpr const char* kNames[] = {"Thin", "ExtraLight", "Light", "Regular", "Medium", "SemiBold", "Bold", "ExtraBold", "Black"};
        name = name.substr(0, name.find('-')) + "-" + kNames[std::clamp((metrics.weight + 50) / 100, 1, 9) - 1];
    }
    return name;
}

pdf_obj* addStream(fz_context* ctx, pdf_document* doc, const void* data, size_t size)
{
    fz_buffer* buffer = nullptr;
    pdf_obj* object = nullptr;
    fz_var(buffer);
    fz_try(ctx)
    {
        buffer = fz_new_buffer_from_copied_data(ctx, static_cast<const unsigned char*>(data), size);
        object = pdf_add_stream(ctx, doc, buffer, nullptr, 0);
    }
    fz_always(ctx) fz_drop_buffer(ctx, buffer);
    fz_catch(ctx) fz_rethrow(ctx);
    return object;
}

} // namespace

AddedFont::AddedFont(const FontFile& file) : m_font(nullptr, pgs_font_close)
{
    const std::vector<unsigned char> data = readAll(file.path);
    m_font.reset(pgs_font_open(data.data(), data.size(), unsigned(std::max(0, file.index)), float(file.weight)));
    if (!m_font)
        fail("このファイルは、フォントとして読めません");
    PgsMetrics metrics;
    pgs_font_metrics(m_font.get(), &metrics);
    if (!mayEmbed(metrics.fsType))
        fail("この書体は、作った会社の決まりで PDF に入れることができません。ほかの書体を選んでください");
    const Bytes bytes(data.data(), data.size());
    const Bytes cff = tableOf(bytes, unsigned(file.index), "CFF ");
    m_cff = cff.size() > 0 || tableOf(bytes, unsigned(file.index), "CFF2").size() > 0;
    if (cff.size() > 0)
        m_charset = cidCharset(cff, metrics.glyphs);
    m_cidKeyed = !m_charset.empty();
}

AddedFont::~AddedFont() = default;

int AddedFont::encode(int unicode, bool vertical)
{
    unsigned glyph = pgs_font_glyph(m_font.get(), unsigned(unicode));
    // 見た目が同じで、フォントによって片方しかない文字
    static constexpr int kTwins[][2] = {{0x301C, 0xFF5E}, {0x2212, 0xFF0D}, {0x2014, 0x2015}, {0x2016, 0x2225}, {0xA0, 0x20}};
    for (const auto& [a, b] : kTwins)
        if (!glyph && (unicode == a || unicode == b))
            glyph = pgs_font_glyph(m_font.get(), unsigned(unicode == a ? b : a));
    if (!glyph)
        return 0;
    if (vertical)
        glyph = pgs_font_vertical(m_font.get(), glyph);
    const unsigned code = m_cidKeyed ? (glyph < m_charset.size() ? m_charset[glyph] : 0) : glyph;
    if (code == 0 || code > 0xFFFF)
        return 0;
    m_used.try_emplace(int(code), Use{glyph, unicode});
    return int(code);
}

float AddedFont::width(int code) const
{
    const auto it = m_used.find(code);
    return it == m_used.end() ? 0 : pgs_font_advance(m_font.get(), it->second.glyph);
}

void AddedFont::add(fz_context* ctx, pdf_document* doc, bool vertical, ObjHandle& out)
{
    PgsMetrics metrics;
    pgs_font_metrics(m_font.get(), &metrics);
    std::vector<unsigned> glyphs;
    for (const auto& [code, use] : m_used)
        glyphs.push_back(use.glyph);
    if (metrics.fsType & 0x100) { // 一部だけを入れることが許されていない
        glyphs.resize(metrics.glyphs);
        for (unsigned i = 0; i < metrics.glyphs; ++i)
            glyphs[i] = i;
    }
    unsigned char* made = nullptr;
    size_t size = 0;
    if (!pgs_font_subset(m_font.get(), glyphs.data(), glyphs.size(), &made, &size))
        fail("この書体から、文字を取り出せませんでした");
    const std::unique_ptr<unsigned char, void (*)(void*)> owner(made, pgs_free);
    Bytes program(made, size);
    if (m_cff) {
        program = tableOf(program, 0, "CFF ");
        // 番号が変わっていると違う文字になるので、確かめる
        const std::vector<unsigned> charset = cidCharset(program, metrics.glyphs);
        for (const auto& [code, use] : m_used)
            if (program.size() == 0 || (!charset.empty() && (use.glyph >= charset.size() || int(charset[use.glyph]) != code)) || (charset.empty() && m_cidKeyed))
                fail("この書体には対応していません");
    }

    unsigned char digest[16];
    fz_md5 md5;
    fz_md5_init(&md5);
    fz_md5_update(&md5, program.data(), program.size());
    fz_md5_final(&md5, digest);
    std::string name;
    for (int i = 0; i < 6; ++i)
        name += char('A' + digest[i] % 26);
    name += '+' + asciiName(m_font.get(), metrics);

    std::string unicodes = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                           "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <ffff>\nendcodespacerange\n";
    std::vector<std::pair<int, float>> widths;
    char text[64];
    size_t done = 0;
    for (const auto& [code, use] : m_used) {
        if (done % 100 == 0)
            unicodes += std::to_string(std::min<size_t>(100, m_used.size() - done)) + " beginbfchar\n";
        if (use.unicode > 0xFFFF)
            std::snprintf(text, sizeof text, "<%04x> <%04x%04x>\n", unsigned(code), 0xD800 + ((unsigned(use.unicode) - 0x10000) >> 10), 0xDC00 + ((unsigned(use.unicode) - 0x10000) & 0x3FF));
        else
            std::snprintf(text, sizeof text, "<%04x> <%04x>\n", unsigned(code), unsigned(use.unicode));
        unicodes += text;
        if (++done % 100 == 0 || done == m_used.size())
            unicodes += "endbfchar\n";
        widths.emplace_back(code, pgs_font_advance(m_font.get(), use.glyph) * 1000);
    }
    unicodes += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";

    const bool serif = metrics.serif || name.find("Mincho") != std::string::npos;
    const auto* pairs = widths.data();
    const size_t count = widths.size();
    const char* base = name.c_str();
    guard(ctx, [&] {
        out.ref() = pdf_add_new_dict(ctx, doc, 8);
        pdf_obj* font = out.get();
        pdf_dict_put(ctx, font, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(ctx, font, PDF_NAME(Subtype), PDF_NAME(Type0));
        pdf_dict_put_name(ctx, font, PDF_NAME(BaseFont), base);
        pdf_dict_put_name(ctx, font, PDF_NAME(Encoding), vertical ? "Identity-V" : "Identity-H");
        pdf_dict_put_drop(ctx, font, PDF_NAME(ToUnicode), addStream(ctx, doc, unicodes.data(), unicodes.size()));

        pdf_obj* descendants = pdf_dict_put_array(ctx, font, PDF_NAME(DescendantFonts), 1);
        pdf_obj* cid = pdf_add_new_dict(ctx, doc, 8);
        pdf_array_push_drop(ctx, descendants, cid);
        pdf_dict_put(ctx, cid, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(ctx, cid, PDF_NAME(Subtype), m_cff ? PDF_NAME(CIDFontType0) : PDF_NAME(CIDFontType2));
        pdf_dict_put_name(ctx, cid, PDF_NAME(BaseFont), base);
        pdf_obj* info = pdf_dict_put_dict(ctx, cid, PDF_NAME(CIDSystemInfo), 3);
        pdf_dict_put_string(ctx, info, PDF_NAME(Registry), "Adobe", 5);
        pdf_dict_put_string(ctx, info, PDF_NAME(Ordering), "Identity", 8);
        pdf_dict_put_int(ctx, info, PDF_NAME(Supplement), 0);
        if (!m_cff)
            pdf_dict_put(ctx, cid, PDF_NAME(CIDToGIDMap), PDF_NAME(Identity));
        pdf_dict_put_int(ctx, cid, PDF_NAME(DW), 1000);
        pdf_obj* w = pdf_dict_put_array(ctx, cid, PDF_NAME(W), int(count) * 2);
        for (size_t i = 0; i < count;) { // 続いた番号はまとめる
            pdf_array_push_int(ctx, w, pairs[i].first);
            pdf_obj* run = pdf_array_push_array(ctx, w, 8);
            size_t k = i;
            do
                pdf_array_push_real(ctx, run, std::round(pairs[k].second * 100) / 100);
            while (++k < count && pairs[k].first == pairs[k - 1].first + 1);
            i = k;
        }

        pdf_obj* d = pdf_add_new_dict(ctx, doc, 12);
        pdf_dict_put_drop(ctx, cid, PDF_NAME(FontDescriptor), d);
        pdf_dict_put(ctx, d, PDF_NAME(Type), PDF_NAME(FontDescriptor));
        pdf_dict_put_name(ctx, d, PDF_NAME(FontName), base);
        pdf_dict_put_int(ctx, d, PDF_NAME(Flags), 4 | (serif ? 2 : 0) | (metrics.italicAngle != 0 ? 64 : 0));
        pdf_dict_put_rect(ctx, d, PDF_NAME(FontBBox), fz_make_rect(std::round(metrics.x0 * 1000), std::round(metrics.y0 * 1000), std::round(metrics.x1 * 1000), std::round(metrics.y1 * 1000)));
        pdf_dict_put_real(ctx, d, PDF_NAME(ItalicAngle), metrics.italicAngle);
        pdf_dict_put_int(ctx, d, PDF_NAME(Ascent), int(std::lround(metrics.ascent * 1000)));
        pdf_dict_put_int(ctx, d, PDF_NAME(Descent), int(std::lround(metrics.descent * 1000)));
        pdf_dict_put_int(ctx, d, PDF_NAME(CapHeight), int(std::lround(metrics.capHeight * 1000)));
        pdf_dict_put_int(ctx, d, PDF_NAME(StemV), std::clamp(metrics.weight, 100, 900) / 5);
        pdf_obj* stream = addStream(ctx, doc, program.data(), program.size());
        if (m_cff) {
            pdf_dict_put_drop(ctx, d, PDF_NAME(FontFile3), stream);
            pdf_dict_put_name(ctx, stream, PDF_NAME(Subtype), "CIDFontType0C");
        } else {
            pdf_dict_put_drop(ctx, d, PDF_NAME(FontFile2), stream);
            pdf_dict_put_int(ctx, stream, PDF_NAME(Length1), int64_t(program.size()));
        }
    });
}

} // namespace pagiseal::pdf
