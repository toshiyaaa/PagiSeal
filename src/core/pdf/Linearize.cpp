#include "core/pdf/Linearize.h"

#include "core/pdf/Context.h"
#include "core/pdf/Document.h"
#include "core/pdf/Guard.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <utility>
#include <vector>

namespace pagiseal::pdf {

namespace {

// 上の桁から詰めていくビット列（見取り図の表に使う）
class Bits {
public:
    void put(uint64_t value, int count)
    {
        for (int i = count - 1; i >= 0; --i) {
            if (m_used == 0)
                m_bytes.push_back(0);
            m_bytes.back() |= static_cast<unsigned char>((value >> i & 1) << (7 - m_used));
            m_used = (m_used + 1) % 8;
        }
    }
    void align() { m_used = 0; } // 表の項目は、種類ごとにバイトの境目から始める
    const std::vector<unsigned char>& bytes() const { return m_bytes; }

private:
    std::vector<unsigned char> m_bytes;
    int m_used = 0;
};

int bitsFor(uint64_t value)
{
    int bits = 0;
    for (; value; value >>= 1)
        ++bits;
    return bits;
}

// ---- ここから put まで、guard の中で呼ぶ

// skipParent なら、上の階層に戻る参照は数えない
void collect(fz_context* c, pdf_obj* obj, bool skipParent, std::vector<int>& out)
{
    if (pdf_is_indirect(c, obj)) {
        out.push_back(pdf_to_num(c, obj));
    } else if (pdf_is_array(c, obj)) {
        for (int i = 0, n = pdf_array_len(c, obj); i < n; ++i)
            collect(c, pdf_array_get(c, obj, i), skipParent, out);
    } else if (pdf_is_dict(c, obj)) {
        for (int i = 0, n = pdf_dict_len(c, obj); i < n; ++i)
            if (!skipParent || !pdf_name_eq(c, pdf_dict_get_key(c, obj, i), PDF_NAME(Parent)))
                collect(c, pdf_dict_get_val(c, obj, i), skipParent, out);
    }
}

void putName(fz_context* c, fz_buffer* out, const char* name)
{
    fz_append_byte(c, out, '/');
    for (const unsigned char* s = reinterpret_cast<const unsigned char*>(name); *s; ++s)
        if (*s <= 32 || *s >= 127 || std::strchr("#()<>[]{}/%", *s))
            fz_append_printf(c, out, "#%02x", *s);
        else
            fz_append_byte(c, out, *s);
}

// 参照の番号を、新しい番号（numbers）に置き換えて書く
void put(fz_context* c, fz_buffer* out, pdf_obj* obj, const int* numbers, int count)
{
    if (pdf_is_indirect(c, obj)) {
        const int n = pdf_to_num(c, obj);
        if (n > 0 && n < count && numbers[n] > 0)
            fz_append_printf(c, out, "%d 0 R", numbers[n]);
        else
            fz_append_string(c, out, "null");
    } else if (pdf_is_dict(c, obj)) {
        fz_append_string(c, out, "<<");
        for (int i = 0, n = pdf_dict_len(c, obj); i < n; ++i) {
            putName(c, out, pdf_to_name(c, pdf_dict_get_key(c, obj, i)));
            fz_append_byte(c, out, ' ');
            put(c, out, pdf_dict_get_val(c, obj, i), numbers, count);
        }
        fz_append_string(c, out, ">>");
    } else if (pdf_is_array(c, obj)) {
        fz_append_byte(c, out, '[');
        for (int i = 0, n = pdf_array_len(c, obj); i < n; ++i) {
            if (i > 0)
                fz_append_byte(c, out, ' ');
            put(c, out, pdf_array_get(c, obj, i), numbers, count);
        }
        fz_append_byte(c, out, ']');
    } else if (pdf_is_string(c, obj)) {
        size_t size = 0;
        const char* s = pdf_to_string(c, obj, &size);
        fz_append_byte(c, out, '<');
        for (size_t i = 0; i < size; ++i)
            fz_append_printf(c, out, "%02x", static_cast<unsigned char>(s[i]));
        fz_append_byte(c, out, '>');
    } else if (pdf_is_name(c, obj)) {
        putName(c, out, pdf_to_name(c, obj));
    } else if (pdf_is_int(c, obj)) {
        fz_append_printf(c, out, "%ld", pdf_to_int64(c, obj));
    } else if (pdf_is_real(c, obj)) {
        fz_append_printf(c, out, "%g", pdf_to_real(c, obj));
    } else if (pdf_is_bool(c, obj)) {
        fz_append_string(c, out, pdf_to_bool(c, obj) ? "true" : "false");
    } else {
        fz_append_string(c, out, "null");
    }
}

std::string take(fz_context* c, fz_buffer* buffer)
{
    unsigned char* data = nullptr;
    const size_t size = fz_buffer_storage(c, buffer, &data);
    return {reinterpret_cast<const char*>(data), size};
}

struct Part {
    std::vector<int> objects; // 元の番号
    int64_t offset = 0, length = 0;
};

} // namespace

void linearize(Context& context, const std::filesystem::path& input, const std::filesystem::path& output)
{
    const Document source(context, input);
    fz_context* c = source.ctx();
    pdf_document* doc = source.pdf();
    if (source.isEncrypted())
        throw std::runtime_error("パスワードの付いた PDF は、Web 用に最適化できません");
    const int pageCount = source.pageCount();
    int count = 0;
    pdf_obj* trailer = nullptr;
    int root = 0, info = 0, version = 0;
    guard(c, [&] {
        count = pdf_xref_len(c, doc);
        trailer = pdf_trailer(c, doc);
        root = pdf_to_num(c, pdf_dict_get(c, trailer, PDF_NAME(Root)));
        pdf_obj* i = pdf_dict_get(c, trailer, PDF_NAME(Info));
        info = pdf_is_indirect(c, i) ? pdf_to_num(c, i) : 0;
        version = pdf_version(c, doc);
    });
    const auto valid = [&](int n) { return n > 0 && n < count; };
    if (pageCount < 1 || !valid(root))
        throw std::runtime_error("Web 用に最適化できない形の PDF です");

    // ページの番号と、上の階層で決めてある項目（ページ自身に書き写す）
    std::vector<int> pages(static_cast<size_t>(pageCount));
    std::vector<int> pageOf(size_t(count), -1);
    pdf_obj* const inherited[] = {PDF_NAME(Resources), PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(Rotate)};
    for (int i = 0; i < pageCount; ++i) {
        int& n = pages[size_t(i)];
        guard(c, [&] { n = pdf_to_num(c, pdf_lookup_page_obj(c, doc, i)); });
        if (!valid(n) || pageOf[size_t(n)] >= 0)
            throw std::runtime_error("Web 用に最適化できない形の PDF です（同じページが 2 回使われています）");
        pageOf[size_t(n)] = i;
    }

    // どの部品が、どの部品を使っているか
    std::vector<std::vector<int>> uses(static_cast<size_t>(count)), down(static_cast<size_t>(count)); // down は、上の階層へ戻るものを除いたもの
    std::vector<char> isStream(size_t(count), 0), isNode(size_t(count), 0), known(size_t(count), 0);
    const auto learn = [&](int n) {
        if (std::exchange(known[size_t(n)], char(1)))
            return;
        std::vector<int>&all = uses[size_t(n)], &below = down[size_t(n)];
        ObjHandle obj(c);
        guard(c, [&] {
            isStream[size_t(n)] = pdf_obj_num_is_stream(c, doc, n) != 0;
            obj.ref() = pdf_load_object(c, doc, n);
            isNode[size_t(n)] = pdf_name_eq(c, pdf_dict_get(c, obj.get(), PDF_NAME(Type)), PDF_NAME(Pages)) != 0;
            collect(c, obj.get(), false, all);
            collect(c, obj.get(), true, below);
            if (pageOf[size_t(n)] >= 0)
                for (pdf_obj* key : inherited)
                    if (!pdf_dict_get(c, obj.get(), key))
                        if (pdf_obj* value = pdf_dict_get_inheritable(c, obj.get(), key)) {
                            collect(c, value, false, all);
                            collect(c, value, true, below);
                        }
        });
        for (std::vector<int>* list : {&all, &below})
            std::erase_if(*list, [&](int k) { return !valid(k); });
    };

    // ページごとに要る部品。ほかのページと、ページの一覧には入らない
    std::vector<std::vector<int>> needs(static_cast<size_t>(pageCount));
    std::vector<int> seen(size_t(count), -1), users(size_t(count), 0);
    for (int p = 0; p < pageCount; ++p) {
        std::vector<int>& list = needs[size_t(p)];
        list.push_back(pages[size_t(p)]);
        seen[size_t(list[0])] = p;
        for (size_t i = 0; i < list.size(); ++i) {
            learn(list[i]);
            ++users[size_t(list[i])];
            for (const int n : down[size_t(list[i])]) {
                if (seen[size_t(n)] == p || pageOf[size_t(n)] >= 0 || n == root)
                    continue;
                seen[size_t(n)] = p;
                learn(n);
                if (!isNode[size_t(n)])
                    list.push_back(n);
            }
        }
    }

    // 並べる順：最初のページ（共通の部品も含む）、残りのページ、2 ページ以上で使う部品、そのほか
    std::vector<char> placed(size_t(count), 0);
    Part first, shared, rest;
    std::vector<Part> others(static_cast<size_t>(pageCount)); // [0] は使わない
    first.objects = needs[0];
    for (const int n : first.objects)
        placed[size_t(n)] = 1;
    placed[size_t(root)] = 1;
    for (int p = 1; p < pageCount; ++p)
        for (const int n : needs[size_t(p)])
            if (!placed[size_t(n)]) {
                placed[size_t(n)] = 1;
                (users[size_t(n)] > 1 ? shared : others[size_t(p)]).objects.push_back(n);
            }
    std::vector<int> queue{root};
    if (valid(info))
        queue.push_back(info);
    std::vector<char> reached(size_t(count), 0);
    for (const int n : queue)
        reached[size_t(n)] = 1;
    for (size_t i = 0; i < queue.size(); ++i) {
        const int n = queue[i];
        learn(n);
        if (!std::exchange(placed[size_t(n)], char(1)))
            rest.objects.push_back(n);
        for (const int k : uses[size_t(n)])
            if (!std::exchange(reached[size_t(k)], char(1)))
                queue.push_back(k);
    }

    // 新しい番号。後ろの部分が 1 から、最初のページの部分がその続き
    std::vector<int> numbers(size_t(count), 0);
    int next = 1;
    const auto number = [&](const Part& part) {
        for (const int n : part.objects)
            numbers[size_t(n)] = next++;
    };
    for (const Part& part : others)
        number(part);
    const int firstShared = next;
    number(shared);
    number(rest);
    const int parameters = next++; // ここから後ろは、最初の相互参照表に載せる
    numbers[size_t(root)] = next++;
    const int hint = next++;
    number(first);
    const int total = next;

    // 中身を文字にする。ストリームのデータは大きいので、書くときに読む
    std::vector<std::string> texts(static_cast<size_t>(count));
    std::vector<int64_t> sizes(size_t(count), 0);
    static constexpr char kStream[] = "\nstream\n", kEndStream[] = "\nendstream", kEnd[] = "\nendobj\n";
    for (int n = 1; n < count; ++n) {
        if (numbers[size_t(n)] == 0)
            continue;
        ObjHandle obj(c);
        BufferHandle text(c), data(c);
        size_t length = 0;
        guard(c, [&] {
            text.ref() = fz_new_buffer(c, 256);
            fz_append_printf(c, text.get(), "%d 0 obj\n", numbers[size_t(n)]);
            obj.ref() = pdf_load_object(c, doc, n);
            if (!isStream[size_t(n)] && pageOf[size_t(n)] < 0) {
                put(c, text.get(), obj.get(), numbers.data(), count);
                return;
            }
            fz_append_string(c, text.get(), "<<");
            for (int i = 0; i < pdf_dict_len(c, obj.get()); ++i) {
                pdf_obj* key = pdf_dict_get_key(c, obj.get(), i);
                if (isStream[size_t(n)] && pdf_name_eq(c, key, PDF_NAME(Length)))
                    continue;
                putName(c, text.get(), pdf_to_name(c, key));
                fz_append_byte(c, text.get(), ' ');
                put(c, text.get(), pdf_dict_get_val(c, obj.get(), i), numbers.data(), count);
            }
            if (pageOf[size_t(n)] >= 0)
                for (pdf_obj* key : inherited)
                    if (!pdf_dict_get(c, obj.get(), key))
                        if (pdf_obj* value = pdf_dict_get_inheritable(c, obj.get(), key)) {
                            putName(c, text.get(), pdf_to_name(c, key));
                            fz_append_byte(c, text.get(), ' ');
                            put(c, text.get(), value, numbers.data(), count);
                        }
            if (isStream[size_t(n)]) {
                data.ref() = pdf_load_raw_stream_number(c, doc, n);
                length = fz_buffer_storage(c, data.get(), nullptr);
                fz_append_printf(c, text.get(), "/Length %zu", length);
            }
            fz_append_string(c, text.get(), ">>");
        });
        texts[size_t(n)] = take(c, text.get());
        sizes[size_t(n)] = int64_t(texts[size_t(n)].size()) + int64_t(std::strlen(kEnd))
                         + (isStream[size_t(n)] ? int64_t(length + std::strlen(kStream) + std::strlen(kEndStream)) : 0);
    }

    // 先頭に置くもの。長さを先に決めておき、あとで数を入れる
    char header[32];
    std::snprintf(header, sizeof header, "%%PDF-%d.%d\n%%\xE2\xE3\xCF\xD3\n", std::max(13, version) / 10, std::max(13, version) % 10);
    const auto parametersText = [&](int64_t size, int64_t hintAt, int64_t hintSize, int64_t firstEnd, int64_t table) {
        char line[240];
        const int used = std::snprintf(line, sizeof line, "%d 0 obj\n<</Linearized 1/L %lld/H [%lld %lld]/O %d/E %lld/N %d/T %lld>>\nendobj", parameters, (long long)size, (long long)hintAt,
                                       (long long)hintSize, numbers[size_t(pages[0])], (long long)firstEnd, pageCount, (long long)table);
        std::string s(line, size_t(used));
        s.resize(200, ' ');
        return s + '\n';
    };
    std::string extra;
    {
        BufferHandle text(c);
        guard(c, [&] {
            text.ref() = fz_new_buffer(c, 256);
            fz_append_printf(c, text.get(), "/Size %d/Root %d 0 R", total, numbers[size_t(root)]);
            if (pdf_obj* value = pdf_dict_get(c, trailer, PDF_NAME(Info))) {
                fz_append_string(c, text.get(), "/Info ");
                put(c, text.get(), value, numbers.data(), count);
            }
            if (pdf_obj* value = pdf_dict_get(c, trailer, PDF_NAME(ID))) {
                fz_append_string(c, text.get(), "/ID ");
                put(c, text.get(), value, numbers.data(), count);
            }
        });
        extra = take(c, text.get());
    }
    const auto entry = [](int64_t offset) {
        char line[32];
        std::snprintf(line, sizeof line, "%010lld 00000 n \n", (long long)offset);
        return std::string(line);
    };
    const auto firstTable = [&](const std::vector<int64_t>& at, int64_t previous) {
        std::string s = "xref\n" + std::to_string(parameters) + ' ' + std::to_string(total - parameters) + '\n';
        for (int n = parameters; n < total; ++n)
            s += entry(at[size_t(n)]);
        char tail[64];
        std::snprintf(tail, sizeof tail, "/Prev %010lld>>\nstartxref\n0\n%%%%EOF\n", (long long)previous);
        return s + "trailer\n<<" + extra + tail;
    };

    // 場所を決める。見取り図の分（hintSize）は、その後ろのものだけがずれる
    std::vector<int64_t> at(size_t(total), 0);
    const int64_t tableAt = int64_t(std::strlen(header)) + int64_t(parametersText(0, 0, 0, 0, 0).size());
    const int64_t rootAt = tableAt + int64_t(firstTable(at, 0).size());
    const int64_t hintAt = rootAt + sizes[size_t(root)];
    int64_t mainTable = 0;
    const auto arrange = [&](int64_t hintSize) {
        int64_t offset = hintAt + hintSize;
        const auto lay = [&](Part& part) {
            part.offset = offset;
            for (const int n : part.objects) {
                at[size_t(numbers[size_t(n)])] = offset;
                offset += sizes[size_t(n)];
            }
            part.length = offset - part.offset;
        };
        lay(first);
        for (Part& part : others)
            lay(part);
        lay(shared);
        lay(rest);
        mainTable = offset;
    };
    at[size_t(parameters)] = int64_t(std::strlen(header));
    at[size_t(numbers[size_t(root)])] = rootAt;
    at[size_t(hint)] = hintAt;

    // 見取り図。この中の場所は、見取り図そのものがないものとして書く決まり
    arrange(0);
    std::vector<int> place(size_t(count), -1); // 共通の部品の表での番号
    {
        int i = 0;
        for (const Part* part : {&first, &shared})
            for (const int n : part->objects)
                place[size_t(n)] = i++;
    }
    Bits table;
    others[0] = first; // 最初のページの分も、同じ表に入れる
    std::vector<std::vector<int>> shares(static_cast<size_t>(pageCount));
    int leastObjects = INT32_MAX, mostObjects = 0, mostShares = 0, lastShare = 0;
    int64_t shortest = INT64_MAX, longest = 0;
    for (int p = 0; p < pageCount; ++p) {
        const Part& part = others[size_t(p)];
        leastObjects = std::min(leastObjects, int(part.objects.size()));
        mostObjects = std::max(mostObjects, int(part.objects.size()));
        shortest = std::min(shortest, part.length);
        longest = std::max(longest, part.length);
        if (p > 0)
            for (const int n : needs[size_t(p)])
                if (place[size_t(n)] >= 0)
                    shares[size_t(p)].push_back(place[size_t(n)]);
        mostShares = std::max(mostShares, int(shares[size_t(p)].size()));
        for (const int n : shares[size_t(p)])
            lastShare = std::max(lastShare, n);
    }
    const int objectBits = bitsFor(uint64_t(mostObjects - leastObjects)), lengthBits = bitsFor(uint64_t(longest - shortest)), shareBits = bitsFor(uint64_t(mostShares)),
              idBits = bitsFor(uint64_t(lastShare));
    table.put(uint64_t(leastObjects), 32);
    table.put(uint64_t(first.offset), 32);
    table.put(uint64_t(objectBits), 16);
    table.put(uint64_t(shortest), 32);
    table.put(uint64_t(lengthBits), 16);
    table.put(0, 32); // 中身のデータは、ページの先頭から読む
    table.put(0, 16);
    table.put(uint64_t(shortest), 32);
    table.put(uint64_t(lengthBits), 16);
    table.put(uint64_t(shareBits), 16);
    table.put(uint64_t(idBits), 16);
    table.put(0, 16);
    table.put(4, 16);
    for (const Part& part : others)
        table.put(part.objects.size() - size_t(leastObjects), objectBits);
    table.align();
    for (const Part& part : others)
        table.put(uint64_t(part.length - shortest), lengthBits);
    table.align();
    for (const auto& list : shares)
        table.put(list.size(), shareBits);
    table.align();
    for (const auto& list : shares)
        for (const int n : list)
            table.put(uint64_t(n), idBits);
    table.align();
    for (const Part& part : others) // 中身のデータの長さ。ページの長さと同じとみなす
        table.put(uint64_t(part.length - shortest), lengthBits);
    table.align();
    const size_t sharedTable = table.bytes().size();
    int64_t least = INT64_MAX, most = 0;
    for (const Part* part : {&first, &shared})
        for (const int n : part->objects) {
            least = std::min(least, sizes[size_t(n)]);
            most = std::max(most, sizes[size_t(n)]);
        }
    const int sizeBits = bitsFor(uint64_t(most - least));
    table.put(shared.objects.empty() ? 0 : uint64_t(firstShared), 32);
    table.put(shared.objects.empty() ? 0 : uint64_t(shared.offset), 32);
    table.put(first.objects.size(), 32);
    table.put(first.objects.size() + shared.objects.size(), 32);
    table.put(0, 16);
    table.put(uint64_t(least), 32);
    table.put(uint64_t(sizeBits), 16);
    for (const Part* part : {&first, &shared})
        for (const int n : part->objects)
            table.put(uint64_t(sizes[size_t(n)] - least), sizeBits);
    table.align();
    for (size_t i = 0; i < first.objects.size() + shared.objects.size(); ++i)
        table.put(0, 1); // MD5 は付けない
    table.align();
    others[0] = {};

    std::string hintText;
    {
        BufferHandle packed(c);
        guard(c, [&] {
            size_t size = 0;
            unsigned char* data = fz_new_deflated_data(c, &size, table.bytes().data(), table.bytes().size(), FZ_DEFLATE_BEST);
            packed.ref() = fz_new_buffer_from_data(c, data, size);
        });
        const std::string data = take(c, packed.get());
        hintText = std::to_string(hint) + " 0 obj\n<</Filter/FlateDecode/S " + std::to_string(sharedTable) + "/Length " + std::to_string(data.size()) + ">>" + kStream + data + kEndStream + kEnd;
    }
    arrange(int64_t(hintText.size()));

    std::string tail = "xref\n0 " + std::to_string(parameters);
    const int64_t tableStart = mainTable + int64_t(tail.size()); // 最初の項目の直前の空白
    tail += "\n0000000000 65535 f \n";
    for (int n = 1; n < parameters; ++n)
        tail += entry(at[size_t(n)]);
    tail += "trailer\n<</Size " + std::to_string(parameters) + ">>\nstartxref\n" + std::to_string(tableAt) + "\n%%EOF\n";
    const int64_t whole = mainTable + int64_t(tail.size());
    if (whole > int64_t(UINT32_MAX))
        throw std::runtime_error("ファイルが大きすぎるため、Web 用に最適化できません");

    std::ofstream out(output, std::ios::binary | std::ios::trunc);
    const auto write = [&](const std::string& s) { out.write(s.data(), std::streamsize(s.size())); };
    const auto writeObject = [&](int n) {
        if (int64_t(out.tellp()) != at[size_t(numbers[size_t(n)])])
            throw std::runtime_error("Web 用に最適化したファイルを書けませんでした");
        write(texts[size_t(n)]);
        if (isStream[size_t(n)]) {
            BufferHandle data(c);
            unsigned char* bytes = nullptr;
            size_t size = 0;
            guard(c, [&] {
                data.ref() = pdf_load_raw_stream_number(c, doc, n);
                size = fz_buffer_storage(c, data.get(), &bytes);
            });
            write(kStream);
            out.write(reinterpret_cast<const char*>(bytes), std::streamsize(size));
            write(kEndStream);
        }
        write(kEnd);
    };
    write(header);
    write(parametersText(whole, hintAt, int64_t(hintText.size()), first.offset + first.length, tableStart));
    write(firstTable(at, mainTable));
    writeObject(root);
    write(hintText);
    for (const int n : first.objects)
        writeObject(n);
    for (const Part& part : others)
        for (const int n : part.objects)
            writeObject(n);
    for (const Part* part : {&shared, &rest})
        for (const int n : part->objects)
            writeObject(n);
    write(tail);
    out.close();
    if (!out)
        throw std::runtime_error("ファイルに書き込めません");
}

} // namespace pagiseal::pdf
