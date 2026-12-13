// MuPDF の longjmp と C++ の例外の境界。MuPDF の関数は必ず guard() の中で呼ぶ。
#pragma once

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <stdexcept>
#include <string>

namespace pagiseal::pdf {

class PdfError : public std::runtime_error {
public:
    PdfError(int code, const std::string& message) : std::runtime_error(message), m_code(code) {}
    int code() const { return m_code; }

private:
    int m_code;
};

// f の中の決まり：
//  ・後始末の要る C++ のオブジェクトを作らない（longjmp でデストラクタが呼ばれない）
//  ・C++ の例外を外に出さない
//  ・結果は、外側で宣言したポインタや数値に参照で書き込む
template <class F>
void guard(fz_context* ctx, F&& f)
{
    int code = FZ_ERROR_NONE;
    char message[512] = "";
    fz_try(ctx)
    {
        f();
    }
    fz_catch(ctx)
    {
        const char* text = fz_convert_error(ctx, &code);
        fz_strlcpy(message, text ? text : "", sizeof message);
    }
    if (code != FZ_ERROR_NONE)
        throw PdfError(code, message);
}

// 後始末つきのポインタ。drop 関数はどれも例外を投げない。
template <class T, void (*Drop)(fz_context*, T*)>
class Handle {
public:
    explicit Handle(fz_context* ctx) : m_ctx(ctx) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    T*& ref() { return m_ptr; }
    T* get() const { return m_ptr; }
    T* operator->() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }
    void reset()
    {
        if (m_ptr)
            Drop(m_ctx, m_ptr);
        m_ptr = nullptr;
    }

private:
    fz_context* m_ctx;
    T* m_ptr = nullptr;
};

inline void dropPdfPage(fz_context* ctx, pdf_page* p) { fz_drop_page(ctx, reinterpret_cast<fz_page*>(p)); }

using PageHandle = Handle<pdf_page, dropPdfPage>;
using StextHandle = Handle<fz_stext_page, fz_drop_stext_page>;
using PixmapHandle = Handle<fz_pixmap, fz_drop_pixmap>;
using BufferHandle = Handle<fz_buffer, fz_drop_buffer>;
using FontHandle = Handle<fz_font, fz_drop_font>;
using FontDescHandle = Handle<pdf_font_desc, pdf_drop_font>;
using ObjHandle = Handle<pdf_obj, pdf_drop_obj>;

} // namespace pagiseal::pdf
