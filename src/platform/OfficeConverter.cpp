#include "platform/OfficeConverter.h"

#include "app/ToolDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>
#include <QTemporaryDir>

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>

#include <comdef.h>
#include <tlhelp32.h>
#endif

namespace pagiseal::app {

namespace {

class OfficeConverter {
    Q_DECLARE_TR_FUNCTIONS(OfficeConverter)
};

[[noreturn]] void fail(const QString& message) { throw std::runtime_error(message.toStdString()); }

bool isPlainText(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == "txt" || suffix == "csv";
}

// UTF-8 の印がない文字だけのファイルは、Office がシフト JIS と取り違える。複製に印を付ける
void markUtf8(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite))
        return;
    const QByteArray data = file.readAll();
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(data);
    if (data.startsWith("\xEF\xBB\xBF") || data.startsWith("\xFF\xFE") || data.startsWith("\xFE\xFF") || decoder.hasError())
        return;
    file.seek(0);
    file.write("\xEF\xBB\xBF" + data);
}

#ifdef Q_OS_WIN

const wchar_t* programId(OfficeApp app)
{
    return app == OfficeApp::Word ? L"Word.Application" : app == OfficeApp::Excel ? L"Excel.Application" : L"PowerPoint.Application";
}

const wchar_t* programFile(OfficeApp app)
{
    return app == OfficeApp::Word ? L"WINWORD.EXE" : app == OfficeApp::Excel ? L"EXCEL.EXE" : L"POWERPNT.EXE";
}

std::set<DWORD> processesOf(OfficeApp app)
{
    std::set<DWORD> found;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE)
        return found;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry))
        if (_wcsicmp(entry.szExeFile, programFile(app)) == 0)
            found.insert(entry.th32ProcessID);
    CloseHandle(list);
    return found;
}

struct ComScope {
    const HRESULT state = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ComScope()
    {
        if (SUCCEEDED(state))
            CoUninitialize();
    }
};

struct Argument {
    const wchar_t* name;
    _variant_t value;
};

// Office の部品（アプリ、文書の一覧、文書など）を、名前で操作する
class Object {
public:
    Object() = default;
    explicit Object(IDispatch* p) : m_p(p) {}
    explicit Object(const _variant_t& v) : m_p(v.vt == VT_DISPATCH ? v.pdispVal : nullptr)
    {
        if (!m_p)
            fail(OfficeConverter::tr("Office から返事がありません"));
    }

    explicit operator bool() const { return m_p != nullptr; }
    Object child(const wchar_t* name) const { return Object(invoke(name, DISPATCH_PROPERTYGET, {})); }
    long number(const wchar_t* name) const { return long(invoke(name, DISPATCH_PROPERTYGET, {})); }
    void set(const wchar_t* name, const _variant_t& value) const { invoke(name, DISPATCH_PROPERTYPUT, {{nullptr, value}}); }
    _variant_t call(const wchar_t* name, const std::vector<Argument>& arguments = {}) const { return invoke(name, DISPATCH_METHOD, arguments); }
    // 版によって、ない設定がある。できなくても続けてよいもの
    template <class F>
    static void attempt(F f)
    {
        try {
            f();
        } catch (const std::exception&) {
        }
    }

private:
    _variant_t invoke(const wchar_t* name, WORD kind, const std::vector<Argument>& arguments) const
    {
        std::vector<LPOLESTR> names{const_cast<LPOLESTR>(name)};
        for (const Argument& a : arguments)
            if (a.name)
                names.push_back(const_cast<LPOLESTR>(a.name));
        std::vector<DISPID> ids(names.size());
        std::vector<VARIANT> values;
        for (const Argument& a : arguments)
            values.push_back(a.value); // 中身は arguments が持っている
        DISPPARAMS params{values.data(), nullptr, UINT(values.size()), 0};
        DISPID put = DISPID_PROPERTYPUT;
        _variant_t result;
        EXCEPINFO problem{};
        HRESULT hr = S_OK;
        // ほかの操作の途中で断られたら、少し待って頼み直す
        for (int attempt = 0; attempt < 150; ++attempt) {
            hr = m_p->GetIDsOfNames(IID_NULL, names.data(), UINT(names.size()), LOCALE_USER_DEFAULT, ids.data());
            if (SUCCEEDED(hr)) {
                if (kind == DISPATCH_PROPERTYPUT) {
                    params.rgdispidNamedArgs = &put;
                    params.cNamedArgs = 1;
                } else if (names.size() > 1) {
                    params.rgdispidNamedArgs = ids.data() + 1;
                    params.cNamedArgs = UINT(names.size() - 1);
                }
                problem = {};
                hr = m_p->Invoke(ids[0], IID_NULL, LOCALE_USER_DEFAULT, kind, &params, kind == DISPATCH_PROPERTYPUT ? nullptr : &result, &problem, nullptr);
            }
            if (hr != RPC_E_CALL_REJECTED && hr != RPC_E_SERVERCALL_RETRYLATER && hr != HRESULT(0x800AC472))
                break;
            Sleep(200);
        }
        if (hr == DISP_E_EXCEPTION && problem.pfnDeferredFillIn)
            problem.pfnDeferredFillIn(&problem);
        const QString detail = problem.bstrDescription ? QString::fromWCharArray(problem.bstrDescription).trimmed() : QString();
        SysFreeString(problem.bstrDescription);
        SysFreeString(problem.bstrSource);
        SysFreeString(problem.bstrHelpFile);
        if (FAILED(hr))
            fail(detail.isEmpty() ? QString::fromWCharArray(_com_error(hr).ErrorMessage()).trimmed() : detail);
        return result;
    }

    IDispatchPtr m_p;
};

_variant_t text(const QString& s) { return _variant_t(reinterpret_cast<const wchar_t*>(s.utf16())); }

// 利用者が使い始めていれば、画面に見える窓がある
bool hasWindow(DWORD process)
{
    struct Search {
        DWORD process;
        bool found;
    } search{process, false};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto* s = reinterpret_cast<Search*>(data);
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        s->found = owner == s->process && IsWindowVisible(window);
        return !s->found;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// PowerPoint は 1 つしか動かない。前の変換のものが閉じ終わるまで、次を動かさない
std::mutex& powerPointTurn()
{
    static auto* turn = new std::mutex; // アプリの終了時に、裏の作業より先に消えないようにする
    return *turn;
}

// 変換のために動かした Office。終わったら閉じる
class Session {
public:
    explicit Session(OfficeApp app) : m_app(app)
    {
        if (app == OfficeApp::PowerPoint)
            m_turn = std::unique_lock(powerPointTurn());
        const std::set<DWORD> before = processesOf(app);
        CLSID id{};
        IDispatch* made = nullptr;
        HRESULT hr = CLSIDFromProgID(programId(app), &id);
        if (SUCCEEDED(hr))
            hr = CoCreateInstance(id, nullptr, CLSCTX_LOCAL_SERVER, IID_IDispatch, reinterpret_cast<void**>(&made));
        if (FAILED(hr))
            fail(OfficeConverter::tr("%1 を動かせませんでした。%1 を一度開いて、使える状態か確かめてください。\n%2")
                     .arg(officeName(app), QString::fromWCharArray(_com_error(hr).ErrorMessage()).trimmed()));
        application = Object(made);
        made->Release();
        std::vector<DWORD> started;
        for (const DWORD p : processesOf(app))
            if (!before.count(p))
                started.push_back(p);
        // 使っている最中の PowerPoint につながったときは、閉じない
        m_own = app != OfficeApp::PowerPoint || before.empty();
        if (m_own && started.size() == 1)
            process = started[0];
    }

    ~Session()
    {
        quit();
        application = {}; // PowerPoint は、閉じ終わるまで返事をしないことがある
        if (m_app != OfficeApp::PowerPoint || !process)
            return;
        if (const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process)) {
            WaitForSingleObject(handle, 60000);
            CloseHandle(handle);
        }
    }

    // 閉じるように頼む。閉じ終わるのは待たない
    void quit()
    {
        if (std::exchange(m_own, false))
            Object::attempt([&] {
                // 変換の間に利用者が同じ Office で文書を開いていたら、閉じずに渡す
                if (application.child(documents()).number(L"Count") > 0)
                    application.set(L"Visible", m_app == OfficeApp::PowerPoint ? _variant_t(-1L) : _variant_t(true));
                else if (m_app == OfficeApp::Word)
                    application.call(L"Quit", {{L"SaveChanges", 0L}});
                else
                    application.call(L"Quit");
            });
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool alive() const
    {
        bool answered = false;
        Object::attempt([&] { answered = bool(application.child(documents())); });
        return answered;
    }

    Object application;
    DWORD process = 0; // 自分が動かしたもの。はっきりしなければ 0

private:
    const wchar_t* documents() const { return m_app == OfficeApp::Word ? L"Documents" : m_app == OfficeApp::Excel ? L"Workbooks" : L"Presentations"; }

    OfficeApp m_app;
    bool m_own = true;
    std::unique_lock<std::mutex> m_turn;
};

constexpr long kNoMacros = 3; // msoAutomationSecurityForceDisable

// パスワードが付いた文書で、見えない所に質問が出て止まらないように、違うパスワードを渡して失敗させる
const wchar_t* const kNoPassword = L"pagiseal-none"; // Excel は 15 文字まで

void exportWord(const Object& word, const QString& input, const QString& output)
{
    word.set(L"DisplayAlerts", 0L);
    word.set(L"AutomationSecurity", kNoMacros);
    const Object document(word.child(L"Documents").call(L"Open", {{L"FileName", text(input)}, {L"ConfirmConversions", false}, {L"ReadOnly", true},
                                                                   {L"AddToRecentFiles", false}, {L"PasswordDocument", kNoPassword}, {L"Visible", false}}));
    try {
        document.call(L"ExportAsFixedFormat", {{L"OutputFileName", text(output)}, {L"ExportFormat", 17L}, {L"OpenAfterExport", false}, {L"OptimizeFor", 0L},
                                               {L"Item", 0L}, {L"IncludeDocProps", true}, {L"CreateBookmarks", 1L}, {L"DocStructureTags", true}});
    } catch (...) {
        Object::attempt([&] { document.call(L"Close", {{L"SaveChanges", 0L}}); });
        throw;
    }
    document.call(L"Close", {{L"SaveChanges", 0L}});
}

void exportExcel(const Object& excel, const QString& input, const QString& output)
{
    // 初めから見えない。Visible に false を入れると、終わったあとも約 1 分残ってしまう
    excel.set(L"DisplayAlerts", false);
    excel.set(L"AutomationSecurity", kNoMacros);
    excel.set(L"EnableEvents", false);
    const Object book(excel.child(L"Workbooks").call(L"Open", {{L"Filename", text(input)}, {L"UpdateLinks", 0L}, {L"ReadOnly", true}, {L"Password", kNoPassword},
                                                                {L"WriteResPassword", kNoPassword}, {L"IgnoreReadOnlyRecommended", true}, {L"AddToMru", false}, {L"Local", true}}));
    try {
        if (isPlainText(input)) // CSV には印刷の設定がない。列の幅を合わせ、横幅を 1 枚に収める
            Object::attempt([&] {
                const Object sheet = book.child(L"ActiveSheet");
                sheet.child(L"Columns").call(L"AutoFit");
                const Object setup = sheet.child(L"PageSetup");
                setup.set(L"Zoom", false);
                setup.set(L"FitToPagesWide", 1L);
                setup.set(L"FitToPagesTall", false);
            });
        book.call(L"ExportAsFixedFormat", {{L"Type", 0L}, {L"Filename", text(output)}, {L"Quality", 0L}, {L"IncludeDocProperties", true},
                                           {L"IgnorePrintAreas", false}, {L"OpenAfterPublish", false}});
    } catch (...) {
        Object::attempt([&] { book.call(L"Close", {{L"SaveChanges", false}}); });
        throw;
    }
    book.call(L"Close", {{L"SaveChanges", false}});
}

void exportPowerPoint(const Object& point, const QString& input, const QString& output)
{
    // 使っている最中の PowerPoint のこともあるので、変えた設定は戻す
    const long alerts = point.number(L"DisplayAlerts"), security = point.number(L"AutomationSecurity");
    const auto restore = [&] {
        Object::attempt([&] { point.set(L"DisplayAlerts", alerts); });
        Object::attempt([&] { point.set(L"AutomationSecurity", security); });
    };
    try {
        point.set(L"DisplayAlerts", 1L);
        point.set(L"AutomationSecurity", kNoMacros);
        // 名前の後ろの「::」で、パスワードを渡せる
        const Object show(point.child(L"Presentations").call(L"Open", {{L"FileName", text(input + "::" + QString::fromWCharArray(kNoPassword) + "::")},
                                                                        {L"ReadOnly", -1L}, {L"Untitled", 0L}, {L"WithWindow", 0L}}));
        try {
            show.call(L"SaveAs", {{L"FileName", text(output)}, {L"FileFormat", 32L}, {L"EmbedTrueTypeFonts", 0L}});
        } catch (...) {
            Object::attempt([&] { show.call(L"Close"); });
            throw;
        }
        show.call(L"Close");
    } catch (...) {
        restore();
        throw;
    }
    restore();
}

#endif

} // namespace

QString officeName(OfficeApp app)
{
    switch (app) {
    case OfficeApp::Word: return QStringLiteral("Microsoft Word");
    case OfficeApp::Excel: return QStringLiteral("Microsoft Excel");
    case OfficeApp::PowerPoint: return QStringLiteral("Microsoft PowerPoint");
    default: return {};
    }
}

OfficeApp officeFor(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (QStringList{"docx", "docm", "doc", "odt", "rtf", "txt"}.contains(suffix))
        return OfficeApp::Word;
    if (QStringList{"xlsx", "xlsm", "xlsb", "xls", "ods", "csv"}.contains(suffix))
        return OfficeApp::Excel;
    if (QStringList{"pptx", "pptm", "ppsx", "ppt", "pps", "odp"}.contains(suffix))
        return OfficeApp::PowerPoint;
    return OfficeApp::None;
}

bool isInstalled(OfficeApp app)
{
#ifdef Q_OS_WIN
    CLSID id{};
    if (app == OfficeApp::None || FAILED(CLSIDFromProgID(programId(app), &id)))
        return false;
    // 消したあとに名前だけ残っていることがあるので、動かすファイルの登録も見る
    wchar_t* name = nullptr;
    if (FAILED(StringFromCLSID(id, &name)))
        return false;
    const std::wstring key = std::wstring(L"CLSID\\") + name + L"\\LocalServer32";
    CoTaskMemFree(name);
    for (const REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
        HKEY opened = nullptr;
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key.c_str(), 0, KEY_READ | view, &opened) == ERROR_SUCCESS) {
            RegCloseKey(opened);
            return true;
        }
    }
#else
    Q_UNUSED(app)
#endif
    return false;
}

QStringList missingOffice(const QStringList& files, const std::function<bool(OfficeApp)>& installed)
{
    QStringList names;
    for (const QString& f : files)
        if (const OfficeApp app = officeFor(f); app != OfficeApp::None && !names.contains(officeName(app)) && !installed(app))
            names << officeName(app);
    return names;
}

#ifdef Q_OS_WIN

struct OfficeBatch::State {
    struct Job {
        OfficeApp app = OfficeApp::None;
        QTemporaryDir work;
        QString input, made, problem;
        bool done = false;
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<Job> job;
    bool closing = false, quitSent = false;
    DWORD process = 0; // 今の仕事をしている Office

    // Office との話は、すべてこの 1 つのスレッドで行う
    static void run(std::shared_ptr<State> self)
    {
        const ComScope com;
        std::map<OfficeApp, std::unique_ptr<Session>> sessions;
        while (true) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock lock(self->mutex);
                self->wake.wait(lock, [&] { return self->closing || (self->job && !self->job->done); });
                if (self->closing)
                    break;
                job = self->job;
            }
            QString problem;
            try {
                auto& session = sessions[job->app];
                if (!session)
                    session = std::make_unique<Session>(job->app);
                {
                    std::lock_guard lock(self->mutex);
                    self->process = session->process;
                }
                if (job->app == OfficeApp::Word)
                    exportWord(session->application, job->input, job->made);
                else if (job->app == OfficeApp::Excel)
                    exportExcel(session->application, job->input, job->made);
                else
                    exportPowerPoint(session->application, job->input, job->made);
            } catch (const std::exception& e) {
                problem = QString::fromUtf8(e.what());
                if (const auto& session = sessions[job->app]; !session || !session->alive())
                    sessions.erase(job->app); // 次のファイルで動かし直す
            }
            std::lock_guard lock(self->mutex);
            self->process = 0;
            job->problem = problem;
            job->done = true;
            self->wake.notify_all();
        }
        sessions.erase(OfficeApp::Word);
        sessions.erase(OfficeApp::Excel);
        if (const auto& last = sessions[OfficeApp::PowerPoint]) // 閉じ終わるまで時間がかかるので、続きは裏で待つ
            last->quit();
        std::lock_guard lock(self->mutex);
        self->quitSent = true;
        self->wake.notify_all();
    }
};

OfficeBatch::OfficeBatch(std::function<bool()> cancelled) : m_cancelled(std::move(cancelled)), m_state(std::make_shared<State>())
{
    std::thread(State::run, m_state).detach();
}

OfficeBatch::~OfficeBatch()
{
    std::unique_lock lock(m_state->mutex);
    m_state->closing = true;
    m_state->wake.notify_all();
    // このすぐあとにアプリが終わっても、Office が残らないようにする
    m_state->wake.wait_for(lock, std::chrono::seconds(5), [&] { return m_state->quitSent; });
}

bool OfficeBatch::convert(const QString& source, const QString& output)
{
    const auto job = std::make_shared<State::Job>();
    job->app = officeFor(source);
    if (job->app == OfficeApp::None)
        fail(OfficeConverter::tr("「%1」は、PDF にできない形式です").arg(QFileInfo(source).fileName()));
    // 複製を開く。元のファイルは変わらず、ほかのソフトで開いていてもよい。文書の中にファイル名が出ることがあるので、名前は同じにする
    QString name = QFileInfo(source).fileName();
    name.replace(u'[', u'(').replace(u']', u')'); // Excel は、この記号が入った名前のファイルを開けない
    job->input = QDir::toNativeSeparators(job->work.filePath(name));
    job->made = QDir::toNativeSeparators(job->work.filePath("pagiseal-output.pdf"));
    if (!job->work.isValid() || !QFile::copy(source, job->input))
        fail(OfficeConverter::tr("ファイルを読めません：%1").arg(QDir::toNativeSeparators(source)));
    QFile::setPermissions(job->input, QFile::permissions(job->input) | QFile::WriteOwner | QFile::WriteUser);
    if (isPlainText(job->input))
        markUtf8(job->input);

    std::unique_lock lock(m_state->mutex);
    m_state->job = job;
    m_state->wake.notify_all();
    while (!job->done) {
        if (m_cancelled && m_cancelled()) {
            // 自分が動かし、利用者が使っていないものだけを止める。ほかは、裏で終わるのに任せる
            if (m_state->process && !hasWindow(m_state->process))
                if (const HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, m_state->process)) {
                    TerminateProcess(handle, 1);
                    CloseHandle(handle);
                }
            return false;
        }
        m_state->wake.wait_for(lock, std::chrono::milliseconds(100));
    }
    QString problem = job->problem;
    lock.unlock();
    if (problem.isEmpty() && !QFile::exists(job->made))
        problem = OfficeConverter::tr("PDF ができていません");
    if (problem.contains(QStringLiteral("パスワード")))
        fail(OfficeConverter::tr("「%1」には、パスワードが付いています。\n%2 で開いて、パスワードを外してから、もう一度お試しください。")
                 .arg(QFileInfo(source).fileName(), officeName(job->app)));
    if (!problem.isEmpty())
        fail(OfficeConverter::tr("「%1」を PDF にできませんでした。\n%2 からの返事：%3")
                 .arg(QFileInfo(source).fileName(), officeName(job->app), problem));
    writeFile(output, readFile(job->made));
    return true;
}

#else

struct OfficeBatch::State {};
OfficeBatch::OfficeBatch(std::function<bool()> cancelled) : m_cancelled(std::move(cancelled)) {}
OfficeBatch::~OfficeBatch() = default;
bool OfficeBatch::convert(const QString&, const QString&) { fail(OfficeConverter::tr("この機能には Microsoft Office が必要です")); }

#endif

} // namespace pagiseal::app
