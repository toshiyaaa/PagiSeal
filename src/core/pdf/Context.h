#pragma once

#include "core/pdf/Guard.h"

#include <array>
#include <filesystem>
#include <memory>
#include <mutex>

namespace pagiseal::pdf {

// MuPDF の作業環境。アプリで 1 つだけ作り、別のスレッドでは clone() したものを使う。
// 複製は、元になった Context より先に破棄すること。
class Context {
public:
    Context();
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    // 埋め込まれていない日本語フォントの代わりに使う、BIZ UD フォントのフォルダ。
    // アプリ全体で 1 つ。文書を開く前に、最初の Context を作ったスレッドで 1 度だけ呼ぶ
    void setJapaneseFontFolder(const std::filesystem::path& folder);

    std::unique_ptr<Context> clone() const;
    fz_context* get() const { return m_ctx; }

private:
    struct Locks {
        std::array<std::mutex, FZ_LOCK_MAX> mutexes;
        fz_locks_context table{};
        Locks();
    };
    Context(fz_context* ctx, std::shared_ptr<Locks> locks);

    std::shared_ptr<Locks> m_locks;
    fz_context* m_ctx = nullptr;
};

} // namespace pagiseal::pdf
