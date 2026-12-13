#include "core/pdf/Context.h"

#include <cstring>

namespace pagiseal::pdf {

namespace {

// MuPDF から呼ばれる関数には利用者のデータを渡せないため、アプリ全体で 1 つ持つ
std::string g_fonts[2][2]; // [明朝か][太字か]

fz_font* loadJapaneseFont(fz_context* ctx, const char* name, int ordering, int serif)
{
    if (ordering != FZ_ADOBE_JAPAN)
        return nullptr;
    const bool bold = name && (std::strstr(name, "Bold") || std::strstr(name, "Heavy"));
    const bool mincho = name && std::strstr(name, "Mincho") ? true : name && std::strstr(name, "Gothic") ? false : serif != 0;
    const std::string& path = g_fonts[mincho][bold];
    return path.empty() ? nullptr : fz_new_font_from_file(ctx, name, path.c_str(), 0, 0);
}

} // namespace

Context::Locks::Locks()
{
    table.user = this;
    table.lock = [](void* user, int n) { static_cast<Locks*>(user)->mutexes[n].lock(); };
    table.unlock = [](void* user, int n) { static_cast<Locks*>(user)->mutexes[n].unlock(); };
}

Context::Context() : m_locks(std::make_shared<Locks>())
{
    m_ctx = fz_new_context(nullptr, &m_locks->table, FZ_STORE_DEFAULT);
    if (!m_ctx)
        throw std::runtime_error("MuPDF を初期化できません");
    try {
        guard(m_ctx, [&] { fz_register_document_handlers(m_ctx); });
    } catch (...) {
        fz_drop_context(m_ctx);
        throw;
    }
    // 警告は標準エラーに出さない（必要なら呼び出し側で記録する）
    fz_set_warning_callback(m_ctx, [](void*, const char*) {}, nullptr);
    fz_set_error_callback(m_ctx, [](void*, const char*) {}, nullptr);
}

Context::Context(fz_context* ctx, std::shared_ptr<Locks> locks) : m_locks(std::move(locks)), m_ctx(ctx) {}

Context::~Context() { fz_drop_context(m_ctx); }

void Context::setJapaneseFontFolder(const std::filesystem::path& folder)
{
    const char* files[2][2] = {{"BIZUDGothic-Regular.ttf", "BIZUDGothic-Bold.ttf"},
                               {"BIZUDMincho-Regular.ttf", "BIZUDMincho-Bold.ttf"}};
    for (int m = 0; m < 2; ++m)
        for (int b = 0; b < 2; ++b) {
            const auto path = folder / files[m][b];
            const auto utf8 = path.u8string();
            std::error_code ec;
            g_fonts[m][b] = std::filesystem::exists(path, ec) ? std::string(utf8.begin(), utf8.end()) : std::string();
        }
    fz_install_load_system_font_funcs(m_ctx, nullptr, loadJapaneseFont, nullptr);
}

std::unique_ptr<Context> Context::clone() const
{
    fz_context* copy = fz_clone_context(m_ctx);
    if (!copy)
        throw std::runtime_error("MuPDF の作業環境を複製できません");
    return std::unique_ptr<Context>(new Context(copy, m_locks));
}

} // namespace pagiseal::pdf
