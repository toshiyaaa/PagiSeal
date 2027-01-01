#include "app/MainWindow.h"

#include "app/AboutDialog.h"
#include "app/DocumentTab.h"
#include "app/DocumentTabs.h"
#include "app/CombineDialog.h"
#include "app/BatchTools.h"
#include "app/CompareTools.h"
#include "app/ConvertTools.h"
#include "app/DocumentTools.h"
#include "app/EditBar.h"
#include "app/EditLayer.h"
#include "app/OcrTools.h"
#include "app/SignTools.h"
#include "app/FormTools.h"
#include "app/ImageFile.h"
#include "app/MarkBar.h"
#include "app/OutlinePanel.h"
#include "app/PageActions.h"
#include "app/PageRange.h"
#include "app/Printing.h"
#include "app/Reader.h"
#include "app/ToolDialog.h"
#include "app/RedactTools.h"
#include "app/Recovery.h"
#include "app/StampLibrary.h"
#include "app/StampPanel.h"
#include "app/TextPicker.h"
#include "app/RecentList.h"
#include "app/SlideShow.h"
#include "app/Theme.h"
#include "app/ThumbnailPanel.h"
#include "app/ToolStrip.h"
#include "app/ToolbarDialog.h"
#include "app/Setup.h"
#include "platform/OfficeConverter.h"

#include <QDateTime>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace pagiseal::app {

namespace {

constexpr int kRecentLimit = 10;
constexpr int kScreenHintTime = 6000;

// Windows では、大文字と小文字だけが違う名前は同じファイル
bool samePath(const QString& a, const QString& b)
{
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

// 用紙の名前と大きさ（例：A4 縦  210 × 297 mm）
QString paperName(const pdf::PageSize& s)
{
    struct Paper {
        const char* name;
        int width, height;
    };
    static constexpr Paper kPapers[] = {{"A0", 841, 1189}, {"A1", 594, 841}, {"A2", 420, 594}, {"A3", 297, 420},
                                        {"A4", 210, 297},  {"A5", 148, 210}, {"A6", 105, 148}, {"B3", 364, 515},
                                        {"B4", 257, 364},  {"B5", 182, 257}, {"B6", 128, 182}, {"Letter", 216, 279}};
    const int w = int(std::lround(s.width * 25.4 / 72)), h = int(std::lround(s.height * 25.4 / 72));
    const QString size = QStringLiteral("%1 × %2 mm").arg(w).arg(h);
    for (const Paper& p : kPapers)
        if (std::abs(std::min(w, h) - p.width) <= 1 && std::abs(std::max(w, h) - p.height) <= 1)
            return QString::fromLatin1(p.name) + u' ' + (w > h ? MainWindow::tr("横") : MainWindow::tr("縦")) + "  " + size;
    return size;
}

} // namespace

MainWindow::MainWindow(const pdf::Context& context) : m_context(context)
{
    setAcceptDrops(true);
    setMinimumSize(900, 600);

    m_stack = new QStackedWidget;
    m_stack->addWidget(buildWelcome());
    m_tabs = new DocumentTabs;
    connect(m_tabs, &DocumentTabs::menuRequested, this, &MainWindow::showTabMenu);
    connect(m_tabs, &DocumentTabs::pulledOut, this, [this](QWidget* page, const QPoint& at) { tabPulledOut(static_cast<DocumentTab*>(page), at); });
    m_stack->addWidget(m_tabs);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        updateState();
        setMode(m_mode); // 今のタブの種類を、切り替えた先の紙面にも合わせる
        QTimer::singleShot(200, this, &MainWindow::checkOutside);
    });

    m_noticeLabel = new QLabel;
    m_paperLabel = new QLabel;
    statusBar()->addWidget(m_noticeLabel, 1);
    statusBar()->addPermanentWidget(m_paperLabel);
    m_handHint = new QLabel(tr("スペースキーを押している間は、紙をつかんで動かせます"));
    statusBar()->addPermanentWidget(m_handHint);
    statusBar()->setSizeGripEnabled(false);

    m_stamps = new StampLibrary(this);
    m_stampPanel = new StampPanel(m_stamps);
    connect(m_stampPanel, &StampPanel::stampChosen, this, &MainWindow::startStamping);
    connect(m_stampPanel, &StampPanel::seamRequested, this, &MainWindow::addSeam);
    m_markBar = new MarkBar;
    m_editBar = new EditBar([this] { return tools(); });
    m_pages = new PageActions(m_context, [this] { return currentTab(); }, this);
    connect(m_pages, &PageActions::openRequested, this, &MainWindow::openFile);

    buildActions();
    buildMenus();
    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins({});
    column->setSpacing(0);
    buildTop();
    buildModes();
    column->addWidget(m_topArea);
    column->addWidget(m_modeArea);
    auto* row = new QHBoxLayout;
    row->setSpacing(0);
    row->addWidget(m_stack, 1);
    row->addWidget(buildPanel());
    column->addLayout(row, 1);
    setCentralWidget(body);
    m_screenHint = new QLabel(tr("F11 キーを押すと、元の画面に戻ります"), body);
    m_screenHint->setObjectName("screenHint");
    m_screenHint->setAttribute(Qt::WA_TransparentForMouseEvents); // 下の紙面の操作を邪魔しない
    m_screenHint->hide();
    showMode(Mode::View);
    applyToolbars();
    refreshIcons();
    refreshWelcome();
    updateState();

    const QSettings settings;
    resize(1320, 900);
    restoreGeometry(settings.value("window/geometry").toByteArray());
    s_windows.append(this);
}

MainWindow::~MainWindow()
{
    s_windows.removeAll(this);
    // 中の部品が消える途中の知らせを受け取らないよう、先に外す
    m_tabs->disconnect(this);
    qDeleteAll(m_links);
    m_links.clear();
}

// ---- 複数のウィンドウ

QList<MainWindow*> MainWindow::s_windows;
QStringList MainWindow::s_closed;

MainWindow* MainWindow::latest() { return s_windows.isEmpty() ? nullptr : s_windows.last(); }

void MainWindow::bringToFront()
{
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}

void MainWindow::openLater(const QStringList& files)
{
    static QStringList waiting;
    static QTimer* timer = nullptr;
    if (!timer) {
        timer = new QTimer(qApp);
        timer->setInterval(200);
        connect(timer, &QTimer::timeout, qApp, [] { openLater({}); });
    }
    waiting += files;
    // 質問の画面や保存の途中で、今のタブを変えない
    const bool busy = QApplication::activeModalWidget() || std::ranges::any_of(s_windows, [](const MainWindow* w) {
        for (int i = 0; i < w->m_tabs->count(); ++i)
            if (static_cast<DocumentTab*>(w->m_tabs->widget(i))->isBusy())
                return true;
        return false;
    });
    if (busy && !waiting.isEmpty()) {
        timer->start();
        return;
    }
    timer->stop();
    const QStringList now = std::exchange(waiting, {});
    if (MainWindow* window = latest(); window && !now.isEmpty())
        window->openFiles(now);
}

MainWindow* MainWindow::newWindow()
{
    auto* window = new MainWindow(m_context);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowState(Qt::WindowNoState);
    const QRect normal = isMaximized() || isFullScreen() ? normalGeometry() : geometry();
    window->resize(normal.size());
    window->move(pos() + QPoint(40, 40));
    window->bringToFront();
    return window;
}

MainWindow* MainWindow::moveTab(DocumentTab* tab, MainWindow* target)
{
    if (m_tabs->indexOf(tab) < 0 || target == this || tab->isBusy() || findChild<SlideShow*>())
        return nullptr;
    m_reader->stop();
    tab->view()->leaveWindow();
    if (tab == currentTab()) {
        m_markBar->setView(nullptr);
        m_editBar->setView(nullptr);
    }
    release(tab);
    m_tabs->removeTab(m_tabs->indexOf(tab));
    if (!target)
        target = newWindow();
    target->adopt(tab);
    target->bringToFront();
    updateState();
    if (m_tabs->count() == 0 && s_windows.size() > 1)
        QTimer::singleShot(0, this, &QWidget::close); // 空になったウィンドウは残さない
    return target;
}

void MainWindow::tabPulledOut(DocumentTab* tab, const QPoint& position)
{
    // Wayland では、ほかのウィンドウの場所がわからない
    if (!QGuiApplication::platformName().startsWith("wayland") && !frameGeometry().contains(position))
        for (auto i = s_windows.rbegin(); i != s_windows.rend(); ++i)
            if (*i != this && (*i)->isVisible() && !(*i)->isMinimized() && !(*i)->isFullScreen() && (*i)->frameGeometry().contains(position)) {
                moveTab(tab, *i);
                return;
            }
    if (m_tabs->count() < 2)
        return; // 1 つだけのタブは、新しいウィンドウにしても同じ
    if (MainWindow* window = moveTab(tab))
        window->move(position - QPoint(160, 20));
}

void MainWindow::showTabMenu(int index, const QPoint& position)
{
    const QPointer<DocumentTab> tab = static_cast<DocumentTab*>(m_tabs->widget(index));
    QMenu menu(this);
    const auto add = [&menu](const QString& text, bool enabled, const QIcon& icon = {}) {
        QAction* a = menu.addAction(icon, text);
        a->setEnabled(enabled);
        return a;
    };
    const QAction* fresh = add(tr("新しいウィンドウへ移す"), m_tabs->count() > 1, theme::icon("window-new"));
    QHash<const QAction*, QPointer<MainWindow>> places;
    for (MainWindow* window : std::as_const(s_windows))
        if (window != this) {
            const DocumentTab* shown = window->currentTab();
            QString name = shown ? QFileInfo(shown->path()).fileName() : tr("（何も開いていません）");
            places[add(tr("「%1」のウィンドウへ移す").arg(name.replace(u'&', "&&")), true, theme::icon("window-move"))] = window;
        }
    menu.addSeparator();
    const QAction* left = add(tr("左へ動かす"), index > 0);
    const QAction* right = add(tr("右へ動かす"), index < m_tabs->count() - 1);
    menu.addSeparator();
    const QAction* folder = add(tr("ファイルのあるフォルダを開く"), true, theme::icon("search-folder"));
    const QAction* copyPath = add(tr("ファイルの場所をコピー"), true, theme::icon("copy"));
    menu.addSeparator();
    const QAction* close = add(tr("閉じる"), true);
    const QAction* others = add(tr("ほかのタブをすべて閉じる"), m_tabs->count() > 1);
    const QAction* chosen = menu.exec(position);
    const int now = tab ? m_tabs->indexOf(tab) : -1;
    if (!chosen || now < 0)
        return;
    if (chosen == fresh)
        moveTab(tab);
    else if (const QPointer<MainWindow> window = places.value(chosen))
        moveTab(tab, window);
    else if (chosen == left || chosen == right)
        m_tabs->tabBar()->moveTab(now, now + (chosen == left ? -1 : 1));
    else if (chosen == folder)
        showFolder(tab->path());
    else if (chosen == copyPath)
        copyToClipboard(QDir::toNativeSeparators(tab->path()));
    else if (chosen == close)
        closeTab(now);
    else if (chosen == others)
        for (int i = m_tabs->count() - 1; i >= 0; --i)
            if (m_tabs->widget(i) != tab && !closeTab(i))
                return;
}

DocumentTab* MainWindow::currentTab() const { return qobject_cast<DocumentTab*>(m_tabs->currentWidget()); }

// ---- メニューとツールバー

QAction* MainWindow::addAction(const QString& text, const QString& iconName, const QKeySequence& key,
                               const std::function<void()>& run)
{
    auto* action = new QAction(text, this);
    if (!key.isEmpty())
        action->setShortcut(key);
    if (!iconName.isEmpty())
        m_icons.emplace_back(action, iconName);
    connect(action, &QAction::triggered, this, run);
    QMainWindow::addAction(action); // メニューを隠した全画面でも、キー操作を使えるようにする
    return action;
}

void MainWindow::buildActions()
{
    const auto view = [this](auto f) {
        return [this, f] {
            if (DocumentTab* tab = currentTab(); tab && tab->isOpen())
                f(tab->view());
        };
    };
    const auto tab = [this](auto f) {
        return [this, f] {
            if (DocumentTab* t = currentTab(); t && t->isOpen())
                f(t);
        };
    };
    using V = PageView*;
    m_open = addAction(tr("開く"), "open", QKeySequence::Open, [this] { chooseFiles(); });
    m_print = addAction(tr("印刷"), "print", QKeySequence::Print, [this] { printCurrent(); });
    m_save = addAction(tr("保存"), "save", QKeySequence::Save, tab([this](DocumentTab* t) { save(t, false); }));
    m_saveAs = addAction(tr("名前を付けて保存…"), {}, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), tab([this](DocumentTab* t) { save(t, true); }));
    m_undo = addAction(tr("元に戻す"), "undo", QKeySequence::Undo, tab([](DocumentTab* t) {
        t->view()->finishInput();
        t->worker()->undo();
    }));
    m_redo = addAction(tr("やり直す"), "redo", {}, tab([](DocumentTab* t) { t->worker()->redo(); }));
    m_redo->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
    const auto go = [this](Mode mode) {
        return [this, mode] {
            if (currentTab())
                setMode(m_mode == mode ? Mode::View : mode);
        };
    };
    addAction(tr("書き込みの道具"), {}, QKeySequence(Qt::Key_F6), go(Mode::Mark));
    addAction(tr("印鑑の一覧"), {}, QKeySequence(Qt::Key_F7), go(Mode::Stamp));
    m_flatten = addAction(tr("書き込みを紙面に焼き付ける…"), "flatten", {}, tab([this](DocumentTab* t) {
        QMessageBox box(QMessageBox::Question, tr("書き込みを紙面に焼き付ける"),
                        tr("印鑑・文字・線などの書き込みを、すべてのページで紙面の一部にします。"
                           "\n焼き付けたあとは、動かしたり消したりできません（直後なら元に戻せます）。\nふせんのコメントは消えます。"),
                        QMessageBox::NoButton, this);
        const QPushButton* yes = box.addButton(tr("焼き付ける"), QMessageBox::AcceptRole);
        box.addButton(tr("やめる"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == yes)
            t->worker()->edit([](pdf::Document& d) { pdf::flattenMarks(d, -1); });
    }));
    m_compress = addAction(tr("サイズを小さくして保存…"), {}, {}, [this] {
        if (const auto options = askCompression(this))
            exportCopy(tr("サイズを小さくして保存"), tr("_軽量"), *options);
    });
    m_web = addAction(tr("Web 用に最適化して保存…"), {}, {}, [this] {
        pdf::SaveOptions options;
        options.web = true;
        exportCopy(tr("Web 用に最適化して保存"), tr("_Web用"), options);
    });
    m_web->setToolTip(tr("Web ページに載せたとき、最初のページから順に表示されるようにします。見た目は変わりません"));
    m_protect = addAction(tr("パスワードを付けて保存…"), "lock", {}, [this] {
        if (const auto options = askProtection(this))
            exportCopy(tr("パスワードを付けて保存"), tr("_保護"), *options);
    });
    m_unprotect = addAction(tr("パスワードを外して保存…"), "unlock", {}, [this] {
        pdf::SaveOptions options;
        options.security = pdf::SaveOptions::Security::Remove;
        exportCopy(tr("パスワードを外して保存"), tr("_保護なし"), options);
    });
    m_properties = addAction(tr("文書の情報…"), "info", QKeySequence(Qt::CTRL | Qt::Key_D), [this] { showProperties(); });
    m_addBookmark = addAction(tr("今のページのしおりを追加"), {}, QKeySequence(Qt::CTRL | Qt::Key_B), tab([this](DocumentTab* t) {
        m_sidebar->setChecked(true);
        t->setSidebarVisible(true);
        t->showOutline();
        t->outline()->addHere();
    }));
    m_close = addAction(tr("閉じる"), {}, QKeySequence(Qt::CTRL | Qt::Key_W), [this] { closeTab(m_tabs->currentIndex()); });
    m_guide = addAction(tr("使い方ガイド"), {}, QKeySequence(Qt::Key_F1), [this] {
        const QString guide = guideFile();
        if (guide.isEmpty())
            QMessageBox::warning(this, tr("使い方ガイド"), tr("使い方ガイドのファイルが見つかりません。アプリを入れ直してください"));
        else
            addOrShow(guide);
    });
    m_quit = addAction(tr("終了"), {}, QKeySequence(Qt::CTRL | Qt::Key_Q), [] { QApplication::closeAllWindows(); });
    m_newWindow = addAction(tr("新しいウィンドウを開く"), {}, QKeySequence(Qt::CTRL | Qt::Key_N), [this] { newWindow(); });
    m_toNewWindow = addAction(tr("今のタブを新しいウィンドウへ移す"), {}, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), [this] {
        if (DocumentTab* t = currentTab(); t && m_tabs->count() > 1)
            moveTab(t);
    });
    m_combine = addAction(tr("PDF と画像をまとめる…"), {}, {}, [this] { combineFiles({}); });
    m_reopen = addAction(tr("閉じたタブをもう一度開く"), {}, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this] { reopenClosed(); });
    m_reload = addAction(tr("ファイルを読み直す"), {}, QKeySequence(Qt::CTRL | Qt::Key_R), [this] { reloadCurrent(); });
    m_showFolder = addAction(tr("ファイルのあるフォルダを開く"), {}, {}, tab([this](DocumentTab* t) { showFolder(t->path()); }));

    m_copy = addAction(tr("コピー"), {}, QKeySequence::Copy, view([](V v) { v->copySelection(); }));
    m_selectPage = addAction(tr("このページの文字をすべて選択"), {}, QKeySequence::SelectAll, view([](V v) { v->selectPageText(); }));
    m_find = addAction(tr("言葉を探す"), "search", QKeySequence::Find, tab([this](DocumentTab* t) {
        m_sidebar->setChecked(true);
        t->setSidebarVisible(true);
        t->showSearch();
    }));
    m_findNext = addAction(tr("次の結果"), {}, QKeySequence(Qt::Key_F3), tab([](DocumentTab* t) { t->findStep(1); }));
    m_findPrevious = addAction(tr("前の結果"), {}, QKeySequence(Qt::SHIFT | Qt::Key_F3), tab([](DocumentTab* t) { t->findStep(-1); }));

    const auto step = [](int direction) {
        return [direction](V v) {
            const bool facing = v->options().spread != Spread::Single;
            v->goToPage(v->currentPage() + direction * (facing && !(v->currentPage() == 0 && v->options().spread == Spread::FacingWithCover) ? 2 : 1));
        };
    };
    m_previous = addAction(tr("前のページ"), "previous", QKeySequence(Qt::CTRL | Qt::Key_PageUp), view(step(-1)));
    m_next = addAction(tr("次のページ"), "next", QKeySequence(Qt::CTRL | Qt::Key_PageDown), view(step(1)));
    m_first = addAction(tr("最初のページ"), {}, QKeySequence(Qt::CTRL | Qt::Key_Home), view([](V v) { v->goToPage(0); }));
    m_last = addAction(tr("最後のページ"), {}, QKeySequence(Qt::CTRL | Qt::Key_End), view([](V v) { v->goToPage(v->pageCount() - 1); }));
    m_goTo = addAction(tr("ページ番号を入力"), {}, QKeySequence(Qt::CTRL | Qt::Key_G), [this] {
        goToPageNumber();
    });
    m_back = addAction(tr("前に見ていた場所へ戻る"), {}, QKeySequence(Qt::ALT | Qt::Key_Left), view([](V v) { v->goBack(); }));
    m_forward = addAction(tr("次に見ていた場所へ進む"), {}, QKeySequence(Qt::ALT | Qt::Key_Right), view([](V v) { v->goForward(); }));

    m_zoomIn = addAction(tr("大きくする"), "zoom-in", {}, view([](V v) { v->zoomStep(1); }));
    m_zoomIn->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Semicolon), QKeySequence(Qt::CTRL | Qt::Key_Equal)});
    m_zoomOut = addAction(tr("小さくする"), "zoom-out", QKeySequence(Qt::CTRL | Qt::Key_Minus), view([](V v) { v->zoomStep(-1); }));
    m_actual = addAction(tr("100%"), {}, QKeySequence(Qt::CTRL | Qt::Key_1), view([](V v) { v->setZoom(1); }));
    m_fitWidth = addAction(tr("横幅に合わせる"), "fit-width", QKeySequence(Qt::CTRL | Qt::Key_2), view([](V v) { v->setFit(Fit::Width); }));
    m_fitPage = addAction(tr("ページ全体を見る"), "fit-page", QKeySequence(Qt::CTRL | Qt::Key_0), view([](V v) { v->setFit(Fit::Page); }));
    m_fitWidth->setCheckable(true);
    m_fitPage->setCheckable(true);
    m_rotateRight = addAction(tr("表示を右に回す"), "rotate-right", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Right),
                              [this] { setLayoutOptions([](LayoutOptions& o) { o.rotation = (o.rotation + 90) % 360; }); });
    m_rotateLeft = addAction(tr("表示を左に回す"), "rotate-left", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Left),
                             [this] { setLayoutOptions([](LayoutOptions& o) { o.rotation = (o.rotation + 270) % 360; }); });

    m_sidebar = addAction(tr("左の一覧"), "sidebar", QKeySequence(Qt::Key_F4), [this] {
        QSettings().setValue("view/sidebar", m_sidebar->isChecked());
        for (int i = 0; i < m_tabs->count(); ++i)
            static_cast<DocumentTab*>(m_tabs->widget(i))->setSidebarVisible(m_sidebar->isChecked());
    });
    m_sidebar->setCheckable(true);
    m_sidebar->setChecked(QSettings().value("view/sidebar", true).toBool());
    m_sidebar->setToolTip(tr("ページ・しおり・検索の一覧を出す、しまう（F4）"));
    m_reader = new Reader(this);
    m_readAloud = addAction(tr("ここから読み上げる"), "speak", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Y), [this] { readAloud(); });
    m_documentActions.push_back(m_readAloud);
    connect(m_reader, &Reader::changed, this, [this] { 
        m_readAloud->setText(m_reader->isReading() ? tr("読み上げを止める") : tr("ここから読み上げる"));
        m_readAloud->setIconText(m_reader->isReading() ? tr("止める") : tr("読み上げ"));
    });
    m_fullScreen = addAction(tr("画面いっぱいに見る"), "full-screen", QKeySequence(Qt::Key_F11), [this] { toggleFullScreen(); });
    m_fullScreen->setCheckable(true);
    m_slideShow = addAction(tr("スライドショー"), "slideshow", QKeySequence(Qt::Key_F5), [this] { startSlideShow(); });
    m_slideShow->setToolTip(tr("今のページから、1 ページずつ画面いっぱいに見せる"));
    m_documentActions.push_back(m_slideShow);

    m_spreads = new QActionGroup(this);
    const std::pair<QString, Spread> spreads[] = {{tr("1 ページずつ"), Spread::Single},
                                                  {tr("見開き"), Spread::Facing},
                                                  {tr("見開き（表紙は 1 ページ）"), Spread::FacingWithCover}};
    for (const auto& [text, spread] : spreads) {
        QAction* a = addAction(text, {}, {}, [this, spread = spread] { setLayoutOptions([spread](LayoutOptions& o) { o.spread = spread; }); });
        a->setCheckable(true);
        a->setData(int(spread));
        m_spreads->addAction(a);
    }
    m_rightToLeft = addAction(tr("右とじ（縦書きの本など）"), {}, {}, [this] {
        setLayoutOptions([this](LayoutOptions& o) { o.rightToLeft = m_rightToLeft->isChecked(); });
    });
    m_rightToLeft->setCheckable(true);

    m_hand = addAction(tr("紙をつかんで動かす"), "hand", {}, [this] {
        if (DocumentTab* t = currentTab(); t && t->isOpen()) {
            t->view()->setHandTool(m_hand->isChecked());
            t->view()->setFocus();
        }
    });
    m_hand->setCheckable(true);
    m_hand->setToolTip(tr("紙面をマウスでつかんで動かす。スペースキーを押している間も、同じことができます"));
    m_repeat = addAction(tr("ほかのページの同じ場所にも押す…"), "repeat", {}, [this] { repeatMark(); });
    m_repeat->setIconText(tr("ほかのページにも"));
    m_repeat->setToolTip(tr("選んでいる印鑑や書き込みを、ほかのページの同じ場所にも置く"));
    m_showPanel = addAction(tr("右の設定の欄"), "panel", QKeySequence(Qt::SHIFT | Qt::Key_F4), [this] {
        QSettings().setValue("view/panel", m_showPanel->isChecked());
        setChromeVisible();
    });
    m_showPanel->setCheckable(true);
    m_showPanel->setChecked(QSettings().value("view/panel", true).toBool());
    m_showPanel->setToolTip(tr("右にある設定の欄を出す、しまう（Shift＋F4）"));
    m_fold = addAction(tr("道具の列をたたむ"), {}, QKeySequence(Qt::CTRL | Qt::Key_F1), [this] {
        QSettings().setValue("view/foldTools", m_fold->isChecked());
        setChromeVisible();
    });
    m_fold->setCheckable(true);
    m_fold->setChecked(QSettings().value("view/foldTools", false).toBool());
    m_customize = addAction(tr("ボタンの並びと大きさを変える…"), {}, {}, [this] { customize("top"); });
    const auto stampTool = [this](const QString& text, const QString& shortText, const QString& icon, const std::function<void()>& run) {
        QAction* a = addAction(text, icon, {}, run);
        a->setIconText(shortText);
        m_documentActions.push_back(a);
        return a;
    };
    m_stampText = stampTool(tr("印鑑を文字で作る…"), tr("文字で作る"), "stamp", [this] { m_stampPanel->createFromText(); });
    m_stampImage = stampTool(tr("印鑑を画像から作る…"), tr("画像から作る"), "image", [this] { m_stampPanel->createFromImage(); });
    m_stampProfile = stampTool(tr("印鑑に入れる名前の設定…"), tr("名前の設定"), "profile", [this] { m_stampPanel->setProfile(); });
    m_seam = stampTool(tr("割印を押す…"), tr("割印を押す"), "seam", [this] { m_stampPanel->chooseSeam(); });

    // 上のボタンに出す短い名前
    const std::pair<QAction*, QString> captions[] = {
        {m_previous, tr("前へ")}, {m_next, tr("次へ")}, {m_zoomIn, tr("大きく")}, {m_zoomOut, tr("小さく")}, {m_fitWidth, tr("横幅いっぱい")},
        {m_fitPage, tr("全体を見る")}, {m_hand, tr("つかんで動かす")}, {m_flatten, tr("焼き付ける")}, {m_protect, tr("パスワード")}, {m_unprotect, tr("パスワード解除")},
        {m_properties, tr("文書の情報")}, {m_readAloud, tr("読み上げ")}, {m_fullScreen, tr("画面いっぱい")}, {m_rotateRight, tr("右に回す")}, {m_rotateLeft, tr("左に回す")}};
    for (const auto& [action, text] : captions)
        action->setIconText(text);
    const std::pair<const char*, QString> spreadLooks[] = {{"single", tr("1 ページずつ")}, {"spread", tr("見開き")}, {"spread", tr("表紙と見開き")}};
    for (int i = 0; i < 3; ++i) {
        m_spreads->actions()[i]->setIconText(spreadLooks[i].second);
        m_icons.emplace_back(m_spreads->actions()[i], spreadLooks[i].first);
    }

    m_blankPdf = makeTool(tr("白紙の PDF を作る…"), {}, {}, blankPdf, false);
    m_fromOffice = makeTool(tr("Word・Excel などを PDF にする…"), {}, {}, [](const ToolContext& t) { officeToPdf(t); }, false);
    m_clipboardToPdf = makeTool(tr("コピーした画像から PDF を作る…"), {}, {}, clipboardToPdf, false);
    m_convert = makeTool(tr("ほかの形式に変換…"), {}, {}, convertPdf);
    m_archive = makeTool(tr("長期保存用（PDF/A）で保存…"), {}, {}, saveArchive);
    m_attachments = makeTool(tr("添付ファイル…"), {}, {}, showAttachments);
    m_copyArea = makeTool(tr("範囲を画像としてコピー"), tr("囲んでコピー"), "copy-area", copyArea);
    m_searchFolder = makeTool(tr("フォルダの中の PDF を検索…"), {}, {}, searchFolder, false);
    m_replaceText = makeTool(tr("文字を探して置き換え…"), {}, {}, replaceAllText);
    m_insertImage = makeTool(tr("画像を入れる…"), {}, {}, insertImage);
    m_insertLink = makeTool(tr("リンクを作る…"), {}, {}, insertLink);
    m_rewrite = makeTool(tr("Word に変換して大きく書き直す…"), {}, {}, rewriteInOffice);
    m_resizeSheets = makeTool(tr("用紙の大きさを変える…"), tr("用紙の大きさ"), "resize", resizeSheets);
    m_detectFields = makeTool(tr("入力欄を自動で見つける…"), {}, {}, detectFields);
    m_exportForm = makeTool(tr("入力した内容を書き出す…"), {}, {}, exportForm);
    m_importForm = makeTool(tr("入力する内容を読み込む…"), {}, {}, importForm);
    m_mergeForm = makeTool(tr("CSV から差し込んで PDF を作る…"), {}, {}, mergeForm);
    m_clearForm = makeTool(tr("はじめの値に戻す…"), {}, {}, clearForm);
    m_flattenForm = makeTool(tr("入力欄を紙面に焼き付ける…"), {}, {}, flattenForm);
    m_redactAreas = makeTool(tr("紙面を囲む"), tr("囲んで塗りつぶす"), "redact", redactAreas);
    m_redactSelection = makeTool(tr("選んでいる文字"), {}, {}, redactSelection);
    m_redactText = makeTool(tr("文字を探す・電話番号などを探す…"), tr("探して塗りつぶす"), "find-replace", markTextForRedaction);
    m_redactPages = makeTool(tr("ページ全体…"), {}, {}, redactPages);
    m_applyRedaction = makeTool(tr("印を付けた場所を消す…"), tr("塗った所を消す"), "erase", applyRedaction);
    m_cleanHidden = makeTool(tr("隠れた情報を消す…"), tr("隠れた情報を消す"), "hidden", cleanHidden);
    m_sign = makeTool(tr("電子署名をする…"), tr("電子署名"), "sign", signPdf);
    m_signatures = makeTool(tr("電子署名を確かめる…"), tr("署名を確かめる"), "sign-check", showSignatures);
    m_certificate = makeTool(tr("自分用の証明書を作る…"), tr("証明書を作る"), "certificate", createCertificate, false);
    m_ocr = makeTool(tr("文字認識（OCR）…"), tr("文字を読み取る"), "ocr", recognizeText);
    m_compare = makeTool(tr("2 つの PDF を比べる…"), tr("2 つを比べる"), "compare", comparePdf);
    m_batch = makeTool(tr("複数の PDF をまとめて処理…"), {}, {}, processMany, false);

    for (QAction* a : m_pages->actions())
        if (a)
            m_documentActions.push_back(a);
    const auto others = {m_compress, m_web, m_protect, m_properties, m_addBookmark, m_reload, m_showFolder, m_print, m_saveAs, m_flatten, m_hand, m_close, m_selectPage, m_find, m_findNext, m_findPrevious, m_previous, m_next,
                         m_first, m_last, m_goTo, m_zoomIn, m_zoomOut, m_actual, m_fitWidth, m_fitPage, m_rotateRight,
                         m_rotateLeft, m_rightToLeft};
    m_documentActions.insert(m_documentActions.end(), others);
    for (QAction* a : m_spreads->actions())
        m_documentActions.push_back(a);
    nameTools();
}

// 列に置ける道具に、並びを覚えるための名札と、ボタン用の絵と短い名前を付ける。
// 名札は設定に残るので、あとから変えない
void MainWindow::nameTools()
{
    struct Name {
        QAction* action;
        const char* id;
        const char* icon = nullptr; // もう絵があるものは nullptr
        QString caption{};
    };
    const QList<QAction*> spreads = m_spreads->actions();
    const std::pair<QString, std::vector<Name>> groups[] = {
        {tr("ファイル"),
         {{m_open, "open"}, {m_save, "save"}, {m_saveAs, "save-as", "save-as", tr("別名で保存")}, {m_print, "print"}, {m_compress, "compress", "compress", tr("小さくして保存")},
          {m_web, "web", "web", tr("Web 用に保存")}, {m_archive, "archive", "archive", tr("長期保存用")}, {m_combine, "combine", "combine", tr("まとめる")},
          {m_fromOffice, "from-office", "from-office", tr("Office から PDF")}, {m_clipboardToPdf, "clipboard-pdf", "clipboard-pdf", tr("画像から PDF")},
          {m_convert, "convert", "convert", tr("ほかの形式に")}, {m_attachments, "attachments", "attachment", tr("添付ファイル")}, {m_properties, "properties"},
          {m_close, "close", "close-file"}, {m_blankPdf, "blank-pdf", "page-blank", tr("白紙から作る")}, {m_reopen, "reopen-tab", "reopen", tr("もう一度開く")},
          {m_reload, "reload", "reload", tr("読み直す")}, {m_showFolder, "show-folder", "open", tr("フォルダを開く")}, {m_newWindow, "window-new", "window-new", tr("新しいウィンドウ")}, {m_toNewWindow, "window-move", "window-move", tr("別ウィンドウへ")}}},
        {tr("編集"),
         {{m_undo, "undo"}, {m_redo, "redo"}, {m_copy, "copy", "copy"}, {m_selectPage, "select-page", "select-all", tr("文字を全部選ぶ")}, {m_copyArea, "copy-area"}, {m_find, "find"},
          {m_findNext, "find-next", "find-next"}, {m_findPrevious, "find-previous", "find-previous"}, {m_searchFolder, "search-folder", "search-folder", tr("フォルダを検索")},
          {m_replaceText, "replace-text", "find-replace", tr("探して置き換え")}, {m_insertImage, "insert-image", "image", tr("画像を入れる")}, {m_insertLink, "insert-link", "link", tr("リンクを作る")},
          {m_rewrite, "rewrite", "word", tr("Word で書き直す")}}},
        {tr("表示"),
         {{m_zoomIn, "zoom-in"}, {m_zoomOut, "zoom-out"}, {m_actual, "actual-size", "actual-size"}, {m_fitWidth, "fit-width"}, {m_fitPage, "fit-page"}, {m_previous, "previous"}, {m_next, "next"},
          {m_first, "first-page", "first-page", tr("最初へ")}, {m_last, "last-page", "last-page", tr("最後へ")}, {m_goTo, "go-to", "go-to", tr("番号で移動")}, {m_back, "back", "back", tr("見ていた所へ")},
          {m_forward, "forward", "forward", tr("次の所へ")}, {spreads[0], "single"}, {spreads[1], "facing"}, {spreads[2], "facing-cover"}, {m_rightToLeft, "right-bound", "right-bound", tr("右とじ")},
          {m_rotateLeft, "view-rotate-left"}, {m_rotateRight, "view-rotate-right"}, {m_hand, "hand"}, {m_fullScreen, "full-screen"}, {m_slideShow, "slideshow"}, {m_readAloud, "read-aloud"},
          {m_sidebar, "sidebar"}, {m_showPanel, "panel", nullptr, tr("右の設定")}, {m_customize, "customize", "toolbar", tr("ボタンの設定")}}},
        {tr("書き込み"), {{m_repeat, "repeat"}, {m_flatten, "flatten"}}},
        {tr("印鑑"), {{m_stampText, "stamp-text"}, {m_stampImage, "stamp-image"}, {m_stampProfile, "stamp-profile"}, {m_seam, "seam"}}},
        {tr("ページ"), {{m_resizeSheets, "resize-sheets"}, {m_addBookmark, "bookmark", "bookmark", tr("しおりを追加")}}},
        {tr("フォーム"),
         {{m_detectFields, "detect-fields", "form-detect", tr("欄を見つける")}, {m_exportForm, "form-export", "form-export", tr("内容を書き出す")}, {m_importForm, "form-import", "form-import", tr("内容を読み込む")},
          {m_mergeForm, "form-merge", "form-merge", tr("CSV から作る")}, {m_clearForm, "form-clear", "form-clear", tr("はじめの値に")}, {m_flattenForm, "form-flatten", "form-flatten", tr("欄を焼き付ける")}}},
        {tr("守る・署名"),
         {{m_redactAreas, "redact-areas"}, {m_redactText, "redact-text"}, {m_redactSelection, "redact-selection", "redact-text", tr("選んだ文字を塗る")}, {m_redactPages, "redact-pages", "redact-page", tr("ページを塗る")},
          {m_applyRedaction, "redact-apply"}, {m_cleanHidden, "clean-hidden"}, {m_sign, "sign"}, {m_signatures, "signatures"}, {m_certificate, "certificate"}, {m_protect, "protect"}, {m_unprotect, "unprotect"}}},
        {tr("ツール"), {{m_ocr, "ocr"}, {m_compare, "compare"}, {m_batch, "batch", "batch", tr("まとめて処理")}, {m_guide, "guide", "guide", tr("使い方")}}}};
    for (const auto& [group, names] : groups) {
        for (const Name& n : names) {
            n.action->setObjectName(n.id);
            if (n.icon)
                m_icons.emplace_back(n.action, n.icon);
            if (!n.caption.isEmpty())
                n.action->setIconText(n.caption);
            m_namedTools.push_back({n.action, group});
        }
        if (group == tr("書き込み"))
            for (QAction* a : m_markBar->tools())
                m_namedTools.push_back({a, group});
        if (group == tr("ページ"))
            for (QAction* a : m_pages->actions())
                if (a)
                    m_namedTools.push_back({a, group});
    }
}

ToolContext MainWindow::tools()
{
    return {m_context, this, currentTab(), m_stamps, [this](const QString& path) { openFile(path); }};
}

QAction* MainWindow::makeTool(const QString& text, const QString& shortText, const QString& icon, void (*run)(const ToolContext&), bool needsDocument)
{
    QAction* action = addAction(text, icon, {}, [this, run, needsDocument] {
        DocumentTab* tab = currentTab();
        if (tab && tab->isOpen())
            tab->view()->finishInput();
        else if (needsDocument)
            return;
        run(tools());
    });
    if (!shortText.isEmpty())
        action->setIconText(shortText);
    if (needsDocument)
        m_documentActions.push_back(action);
    return action;
}

void MainWindow::buildMenus()
{
    QMenu* file = menuBar()->addMenu(tr("ファイル(&F)"));
    file->addAction(m_open);
    m_recentMenu = file->addMenu(tr("最近使ったファイル"));
    file->addActions({m_reopen, m_reload, m_showFolder});
    file->addSeparator();
    file->addActions({m_newWindow, m_toNewWindow});
    file->addSeparator();
    file->addActions({m_save, m_saveAs, m_compress, m_web, m_archive});
    file->addSeparator();
    file->addActions({m_blankPdf, m_combine});
    file->addActions({m_fromOffice, m_clipboardToPdf, m_convert});
    file->addSeparator();
    file->addActions({m_attachments, m_properties});
    file->addSeparator();
    file->addAction(m_print);
    file->addSeparator();
    file->addActions({m_close, m_quit});

    QMenu* edit = menuBar()->addMenu(tr("編集(&E)"));
    edit->addActions({m_undo, m_redo});
    edit->addSeparator();
    edit->addActions({m_copy, m_selectPage, m_copyArea});
    edit->addSeparator();
    edit->addActions({m_find, m_findNext, m_findPrevious, m_searchFolder});
    edit->addSeparator();
    edit->addActions({m_editBar->contentMode(), m_replaceText, m_insertImage, m_insertLink, m_rewrite});

    QMenu* viewMenu = menuBar()->addMenu(tr("表示(&V)"));
    viewMenu->addActions({m_zoomIn, m_zoomOut, m_actual, m_fitWidth, m_fitPage});
    viewMenu->addSeparator();
    QMenu* go = viewMenu->addMenu(tr("ページの移動"));
    go->addActions({m_previous, m_next, m_first, m_last, m_goTo});
    go->addSeparator();
    go->addActions({m_back, m_forward});
    QMenu* spread = viewMenu->addMenu(tr("ページの並べ方"));
    spread->addActions(m_spreads->actions());
    spread->addSeparator();
    spread->addAction(m_rightToLeft);
    viewMenu->addActions({m_rotateRight, m_rotateLeft});
    viewMenu->addSeparator();
    viewMenu->addActions({m_hand, m_slideShow, m_readAloud});
    viewMenu->addSeparator();
    viewMenu->addActions({m_sidebar, m_showPanel, m_fold, m_fullScreen});
    viewMenu->addSeparator();
    viewMenu->addAction(m_customize);
    viewMenu->addSeparator();

    QMenu* size = viewMenu->addMenu(tr("画面の文字の大きさ"));
    auto* sizes = new QActionGroup(this);
    const QString sizeNames[] = {tr("標準"), tr("大きい"), tr("とても大きい")};
    for (int i = 0; i < 3; ++i) {
        QAction* a = size->addAction(sizeNames[i], this, [i] {
            theme::saveTextSize(i);
            theme::apply(theme::savedMode());
        });
        a->setCheckable(true);
        a->setChecked(theme::savedTextSize() == i);
        sizes->addAction(a);
    }

    QMenu* theme = viewMenu->addMenu(tr("画面の色（明るい・暗い）"));
    auto* modes = new QActionGroup(this);
    const std::pair<QString, theme::Mode> modeNames[] = {{
#ifdef Q_OS_WIN
        tr("Windows に合わせる"),
#else
        tr("パソコンの設定に合わせる"),
#endif
        theme::Mode::System},
                                                         {tr("明るい"), theme::Mode::Light},
                                                         {tr("暗い"), theme::Mode::Dark}};
    for (const auto& [text, mode] : modeNames) {
        QAction* a = theme->addAction(text, this, [mode = mode] {
            theme::saveMode(mode);
            theme::apply(mode);
        });
        a->setCheckable(true);
        a->setChecked(theme::savedMode() == mode);
        modes->addAction(a);
    }
    // ほかのウィンドウで変えたときも、印を合わせる
    connect(viewMenu, &QMenu::aboutToShow, this, [sizes, modes] {
        sizes->actions()[theme::savedTextSize()]->setChecked(true);
        modes->actions()[int(theme::savedMode())]->setChecked(true);
    });

    QMenu* marks = menuBar()->addMenu(tr("書き込み(&M)"));
    marks->addAction(tr("印鑑を押す"), this, [this] {
        if (currentTab())
            setMode(Mode::Stamp);
    });
    marks->addActions({m_stampText, m_stampImage, m_stampProfile, m_seam});
    marks->addSeparator();
    marks->addAction(m_repeat);
    marks->addSeparator();
    for (QAction* a : m_markBar->tools())
        marks->addAction(a);
    marks->addSeparator();
    marks->addAction(m_flatten);

    QMenu* pages = menuBar()->addMenu(tr("ページ(&P)"));
    m_pages->fill(pages);
    pages->addAction(m_resizeSheets);
    pages->addSeparator();
    pages->addAction(m_addBookmark);

    QMenu* form = menuBar()->addMenu(tr("フォーム(&O)"));
    form->addAction(m_editBar->formMode());
    form->addAction(m_detectFields);
    form->addSeparator();
    form->addActions({m_exportForm, m_importForm, m_mergeForm});
    form->addSeparator();
    form->addActions({m_clearForm, m_flattenForm});

    QMenu* protect = menuBar()->addMenu(tr("保護と署名(&S)"));
    QMenu* redact = protect->addMenu(tr("黒く塗りつぶして消す場所に印を付ける"));
    redact->addActions({m_redactAreas, m_redactSelection, m_redactText, m_redactPages});
    protect->addActions({m_applyRedaction, m_cleanHidden});
    protect->addSeparator();
    protect->addActions({m_sign, m_signatures, m_certificate});
    protect->addSeparator();
    protect->addActions({m_protect, m_unprotect});

    QMenu* toolMenu = menuBar()->addMenu(tr("ツール(&T)"));
    toolMenu->addActions({m_ocr, m_compare, m_batch});

    QMenu* help = menuBar()->addMenu(tr("ヘルプ(&H)"));
    help->addAction(m_guide);
    help->addSeparator();
    help->addAction(tr("PagiSeal について"), this, &MainWindow::showAbout);
}

// いつも使うものだけを並べる
void MainWindow::buildTop()
{
    m_topArea = new QWidget;
    m_topArea->setObjectName("topArea");
    auto* layout = new QVBoxLayout(m_topArea);
    layout->setContentsMargins({});
    m_top = new ToolStrip;
    layout->addWidget(m_top);
    for (QAction* a : {m_open, m_save, m_print, m_undo, m_redo})
        m_top->addTool(a);
    m_top->addGap();
    m_top->addTool(m_previous);
    m_pageInput = new QLineEdit;
    m_pageInput->setAlignment(Qt::AlignRight);
    m_pageInput->setAccessibleName(tr("ページ番号"));
    m_pageInput->setToolTip(tr("見たいページの番号を入れて、Enter キーを押します"));
    m_pageInput->setFixedWidth(64);
    m_pageTotal = new QLabel;
    m_top->addField(m_pageInput, "page-input");
    m_top->addField(m_pageTotal, "page-input");
    m_top->addTool(m_next);
    m_top->addGap();
    m_top->addTool(m_zoomOut);
    m_zoomInput = new QComboBox;
    m_zoomInput->setEditable(true);
    m_zoomInput->setInsertPolicy(QComboBox::NoInsert);
    m_zoomInput->setAccessibleName(tr("表示の大きさ"));
    for (const int percent : {50, 75, 100, 125, 150, 200, 300, 400})
        m_zoomInput->addItem(QStringLiteral("%1%").arg(percent));
    m_zoomInput->setFixedWidth(96);
    m_top->addField(m_zoomInput, "zoom-input");
    for (QAction* a : {m_zoomIn, m_fitWidth, m_fitPage})
        m_top->addTool(a);
    m_top->addGap();
    for (QAction* a : {m_hand, m_find, m_sidebar, m_showPanel})
        m_top->addTool(a);
    for (QAction* a : {m_redo, m_fitWidth, m_fitPage, m_hand}) // メニューやキーでも使えるもの
        a->setPriority(QAction::LowPriority);
    for (QAction* a : {m_next, m_sidebar, m_showPanel}) // 狭い画面でも残す
        a->setPriority(QAction::HighPriority);

    connect(m_pageInput, &QLineEdit::returnPressed, this, [this] {
        DocumentTab* tab = currentTab();
        bool ok = false;
        // 全角の数字でも受け付ける
        const int page = m_pageInput->text().normalized(QString::NormalizationForm_KC).trimmed().toInt(&ok);
        if (!tab || !tab->isOpen())
            return;
        if (ok)
            tab->view()->goToPage(page - 1);
        updatePage();
        tab->view()->setFocus();
    });
    const auto zoomTyped = [this] {
        DocumentTab* tab = currentTab();
        bool ok = false;
        QString text = m_zoomInput->currentText().normalized(QString::NormalizationForm_KC);
        const double percent = text.remove(u'%').trimmed().toDouble(&ok);
        if (!tab || !tab->isOpen())
            return;
        if (ok)
            tab->view()->setZoom(percent / 100);
        updateState();
        tab->view()->setFocus();
    };
    connect(m_zoomInput->lineEdit(), &QLineEdit::returnPressed, this, zoomTyped);
    connect(m_zoomInput, &QComboBox::activated, this, zoomTyped);
}

// ---- 上のタブと、選んだものの道具

void MainWindow::buildModes()
{
    m_modeArea = new QWidget;
    m_modeArea->setObjectName("topArea");
    auto* layout = new QVBoxLayout(m_modeArea);
    layout->setContentsMargins({});
    layout->setSpacing(0);
    m_modeTabs = new QTabBar;
    m_modeTabs->setObjectName("modeTabs");
    m_modeTabs->setDrawBase(false);
    m_modeTabs->setExpanding(false);
    m_modeTabs->setFocusPolicy(Qt::TabFocus);
    for (const QString& name : {tr("見る"), tr("書き込み"), tr("印鑑"), tr("文字を直す"), tr("フォーム"), tr("ページの整理"), tr("守る・署名")})
        m_modeTabs->addTab(name);
    m_modeTabs->setToolTip(tr("ダブルクリックすると、下の道具の列をたたみます。もう一度で元に戻ります"));
    connect(m_modeTabs, &QTabBar::tabBarDoubleClicked, this, [this](int index) {
        if (index >= 0)
            m_fold->trigger();
    });
    auto* tabRow = new QHBoxLayout;
    tabRow->setContentsMargins(0, 0, 10, 0);
    tabRow->addWidget(m_modeTabs);
    tabRow->addStretch();
    m_foldButton = new QToolButton;
    m_foldButton->setObjectName("foldButton");
    m_foldButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_foldButton->setFocusPolicy(Qt::TabFocus);
    m_foldButton->setIconSize({20, 20});
    connect(m_foldButton, &QToolButton::clicked, m_fold, &QAction::trigger);
    tabRow->addWidget(m_foldButton);
    layout->addLayout(tabRow);
    m_modeRows = new QStackedWidget;
    m_modeRows->setObjectName("toolArea");
    m_modeRows->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    layout->addWidget(m_modeRows);

    const auto row = [this](const std::vector<QAction*>& actions) {
        auto* strip = new ToolStrip;
        for (QAction* a : actions)
            if (a)
                strip->addTool(a);
            else
                strip->addGap();
        m_modeRows->addWidget(strip);
    };
    const QList<QAction*> spreads = m_spreads->actions();
    row({spreads[0], spreads[1], spreads[2], nullptr, m_rotateLeft, m_rotateRight, m_fullScreen, m_slideShow, nullptr, m_readAloud, m_copyArea, m_ocr, m_compare, m_properties});
    m_modeRows->addWidget(m_markBar);
    m_markBar->addGap();
    m_markBar->addTool(m_flatten);
    row({m_stampText, m_stampImage, m_stampProfile, nullptr, m_seam, m_repeat});
    m_modeRows->addWidget(m_editBar); // 文字を直すときと、フォームを作るときで同じ列を使う
    std::vector<QAction*> pages = m_pages->actions();
    pages.push_back(m_resizeSheets);
    row(pages);
    row({m_redactAreas, m_redactText, m_applyRedaction, nullptr, m_sign, m_signatures, m_certificate, nullptr, m_protect, m_unprotect, m_cleanHidden});

    connect(m_modeTabs, &QTabBar::currentChanged, this, [this](int i) {
        if (!m_changingMode)
            setMode(Mode(i));
    });

    // 利用者が並べ替えられる列。文字を直すときとフォームを作るときは、同じ列を別々の並びで使う
    const auto strip = [this](int i) { return static_cast<ToolStrip*>(m_modeRows->widget(i)); };
    const auto idsOf = [](const std::vector<QAction*>& actions) {
        QStringList ids;
        for (const QAction* a : actions)
            ids << a->objectName();
        return ids;
    };
    m_strips = {{"top", tr("いちばん上の列"), m_top, m_top->defaults()},
                {"view", tr("［見る］の列"), strip(0), strip(0)->defaults()},
                {"mark", tr("［書き込み］の列"), strip(1), strip(1)->defaults()},
                {"stamp", tr("［印鑑］の列"), strip(2), strip(2)->defaults()},
                {"content", tr("［文字を直す］の列"), m_editBar, idsOf(m_editBar->contentTools())},
                {"form", tr("［フォーム］の列"), m_editBar, idsOf(m_editBar->formTools())},
                {"pages", tr("［ページの整理］の列"), strip(4), strip(4)->defaults()},
                {"protect", tr("［守る・署名］の列"), strip(5), strip(5)->defaults()}};
    for (const StripRow& r : m_strips)
        if (r.key != "form")
            connect(r.strip, &ToolStrip::menuRequested, this, [this, key = r.key](const QString& id, const QPoint& at) {
                showStripMenu(key == "content" && m_mode == Mode::Form ? QStringLiteral("form") : key, id, at);
            });
}

// ---- ボタンの並び

QStringList MainWindow::planFor(const QString& key) const
{
    const QString saved = QSettings().value("toolbar/" + key).toString(); // 例：1:open,save,|,print（先頭は形式の版）
    if (saved.startsWith("1:"))
        return saved.mid(2).split(u',', Qt::SkipEmptyParts);
    return std::ranges::find(m_strips, key, &StripRow::key)->defaults;
}

void MainWindow::savePlan(const QString& key, const QStringList& ids)
{
    if (ids == std::ranges::find(m_strips, key, &StripRow::key)->defaults)
        QSettings().remove("toolbar/" + key);
    else
        QSettings().setValue("toolbar/" + key, "1:" + ids.join(u','));
    for (MainWindow* window : std::as_const(s_windows))
        window->applyToolbars();
}

void MainWindow::applyToolbars()
{
    const auto find = [this](const QString& id) -> QAction* {
        for (const NamedTool& t : m_namedTools)
            if (t.action->objectName() == id)
                return t.action;
        return nullptr;
    };
    for (const StripRow& r : m_strips) {
        if (r.strip == m_editBar && (r.key == "form") != (m_mode == Mode::Form))
            continue;
        r.strip->setPlan(planFor(r.key), find);
        r.strip->refreshSize();
    }
}

void MainWindow::showStripMenu(const QString& key, const QString& id, const QPoint& position)
{
    QMenu menu(this);
    const QAction* change = menu.addAction(theme::icon("toolbar"), m_customize->text());
    const QAction* hide = id.isEmpty() ? nullptr : menu.addAction(tr("このボタンを外す"));
    menu.addSeparator();
    const QAction* reset = menu.addAction(tr("この列をはじめに戻す"));
    const QAction* chosen = menu.exec(position);
    if (!chosen)
        return;
    if (chosen == change) {
        customize(key);
    } else if (chosen == hide) {
        QStringList plan = planFor(key);
        plan.removeAll(id);
        savePlan(key, plan);
    } else if (chosen == reset) {
        savePlan(key, std::ranges::find(m_strips, key, &StripRow::key)->defaults);
    }
}

void MainWindow::customize(const QString& key)
{
    const Mode before = m_mode;
    const int size = theme::savedIconSize();
    std::vector<ToolRow> rows;
    QHash<QString, QStringList> saved;
    for (const StripRow& r : m_strips) {
        ToolRow row{r.key, r.title, planFor(r.key), r.defaults, {}};
        saved[r.key] = row.plan;
        const auto choose = [&row](const QAction* a, const QString& group, const QString& name = {}) {
            QString text = name.isEmpty() ? a->text() : name;
            row.choices.push_back({a->objectName(), text.remove(u'…'), group, a->icon()});
        };
        if (r.key == "top") {
            row.choices.push_back({"page-input", tr("ページ番号の欄"), tr("入力する欄"), theme::icon("go-to")});
            row.choices.push_back({"zoom-input", tr("表示の大きさの欄"), tr("入力する欄"), theme::icon("actual-size")});
        }
        // 編集の列にはじめからある道具は、その編集をしている間だけ使える
        QStringList same;
        if (r.strip == m_editBar) {
            for (const QAction* a : r.key == "form" ? m_editBar->formTools() : m_editBar->contentTools())
                choose(a, tr("この列だけの道具"));
            same = r.key == "form" ? QStringList{"detect-fields"} : QStringList{"insert-image", "insert-link", "replace-text", "rewrite"};
        }
        for (const NamedTool& t : m_namedTools)
            if (!same.contains(t.action->objectName()))
                choose(t.action, t.group, t.action == m_readAloud ? tr("ここから読み上げる") : QString());
        rows.push_back(std::move(row));
    }
    const auto show = [this](const QString& k) { // 変える列を、後ろに出しておく
        const QStringList keys{"view", "mark", "stamp", "content", "form", "pages", "protect"};
        if (const int i = int(keys.indexOf(k)); i >= 0 && currentTab())
            setMode(Mode(i));
    };
    ToolbarDialog dialog(std::move(rows), key, size, this);
    connect(&dialog, &ToolbarDialog::rowChosen, this, show);
    connect(&dialog, &ToolbarDialog::planChanged, this, &MainWindow::savePlan);
    const auto setSize = [](int s) {
        theme::saveIconSize(s);
        for (MainWindow* window : std::as_const(s_windows))
            window->applyToolbars();
    };
    connect(&dialog, &ToolbarDialog::iconSizeChanged, this, setSize);
    show(key);
    if (!dialog.run()) {
        for (auto i = saved.cbegin(); i != saved.cend(); ++i)
            savePlan(i.key(), i.value());
        setSize(size);
    }
    if (currentTab())
        setMode(before);
}

void MainWindow::goToPageNumber()
{
    if (m_pageInput->isVisible()) {
        m_pageInput->setFocus();
        m_pageInput->selectAll();
        return;
    }
    // 全画面のときや、番号の欄を外しているとき
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    bool ok = false;
    const int count = tab->view()->pageCount();
    const int page = QInputDialog::getInt(this, tr("ページの移動"), tr("ページ番号（1～%1）").arg(count), tab->view()->currentPage() + 1, 1, count, 1, &ok);
    if (ok)
        tab->view()->goToPage(page - 1);
}

QWidget* MainWindow::buildPanel()
{
    m_panel = new QWidget;
    m_panel->setObjectName("sidePanel");
    m_panel->setAttribute(Qt::WA_StyledBackground);
    m_panel->setFixedWidth(theme::kPanelWidth);
    auto* layout = new QVBoxLayout(m_panel);
    layout->setContentsMargins(14, 14, 14, 10);
    m_panelPages = new QStackedWidget;
    layout->addWidget(m_panelPages);
    auto* about = new QWidget;
    auto* rows = new QVBoxLayout(about);
    rows->setContentsMargins({});
    auto* title = new QLabel(tr("この文書について"));
    title->setObjectName("panelTitle");
    rows->addWidget(title);
    m_info = new QLabel;
    m_info->setWordWrap(true);
    m_info->setTextFormat(Qt::RichText);
    rows->addWidget(m_info);
    rows->addStretch();
    for (QWidget* w : {about, m_markBar->panel(), static_cast<QWidget*>(m_stampPanel), m_editBar->panel()})
        m_panelPages->addWidget(w);
    return m_panel;
}

void MainWindow::setMode(Mode mode)
{
    DocumentTab* tab = currentTab();
    if (tab && tab->isOpen()) {
        m_changingMode = true;
        PageView* view = tab->view();
        view->finishInput();
        view->setHandTool(false);
        view->marks()->setTool(Tool::Select);
        view->editing()->setMode(mode == Mode::Content ? EditMode::Content : mode == Mode::Form ? EditMode::Form : EditMode::View);
        m_changingMode = false;
        view->setFocus();
    }
    showMode(mode);
}

void MainWindow::showMode(Mode mode)
{
    const bool wasForm = m_mode == Mode::Form;
    m_mode = mode;
    if (wasForm != (mode == Mode::Form))
        applyToolbars(); // 編集の列は、フォームのときだけ別の並びになる
    const bool was = std::exchange(m_changingMode, true);
    m_modeTabs->setCurrentIndex(int(mode));
    m_changingMode = was;
    static constexpr int kRows[] = {0, 1, 2, 3, 3, 4, 5}, kPanels[] = {0, 1, 2, 3, 3, 0, 0};
    m_modeRows->setCurrentIndex(kRows[int(mode)]);
    m_panelPages->setCurrentIndex(kPanels[int(mode)]);
}

void MainWindow::followView()
{
    DocumentTab* tab = currentTab();
    if (m_changingMode || !tab || !tab->isOpen())
        return;
    const EditMode edit = tab->view()->editing()->mode();
    const Tool tool = tab->view()->marks()->tool();
    if (edit == EditMode::Content)
        showMode(Mode::Content);
    else if (edit == EditMode::Form)
        showMode(Mode::Form);
    else if (tool == Tool::Stamp)
        showMode(Mode::Stamp);
    else if (tool != Tool::Select)
        showMode(Mode::Mark);
    else if (m_mode == Mode::Content || m_mode == Mode::Form)
        showMode(Mode::View);
}

// 全画面、はじめの画面、利用者の設定に合わせて、まわりの部品を出し分ける
void MainWindow::setChromeVisible()
{
    const bool full = isFullScreen(), any = m_tabs->count() > 0;
    menuBar()->setVisible(!full);
    statusBar()->setVisible(!full);
    m_tabs->tabBar()->setVisible(!full);
    m_handHint->setVisible(any);
    m_topArea->setVisible(!full && any);
    m_modeArea->setVisible(!full && any);
    const bool folded = m_fold->isChecked();
    m_modeRows->setVisible(!folded);
    m_foldButton->setText(folded ? tr("道具を出す") : tr("たたむ"));
    m_foldButton->setToolTip(folded ? tr("道具の列を出す（Ctrl＋F1）") : tr("道具の列をたたんで、紙面を広く使う（Ctrl＋F1）"));
    m_foldButton->setIcon(theme::icon(folded ? "unfold" : "fold"));
    if (!full)
        m_screenHint->hide();
    m_panel->setVisible(!full && any && m_showPanel->isChecked());
}

void MainWindow::refreshIcons()
{
    for (const auto& [action, name] : m_icons)
        action->setIcon(theme::icon(name));
    m_foldButton->setIcon(theme::icon(m_fold->isChecked() ? "unfold" : "fold"));
    m_markBar->refreshIcons();
    m_editBar->refreshIcons();
    m_pages->refreshIcons();
}

// ---- はじめの画面

QWidget* MainWindow::buildWelcome()
{
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    auto* box = new QWidget;
    box->setMaximumWidth(theme::kWelcomeWidth);
    auto* layout = new QVBoxLayout(box);
    layout->setSpacing(theme::kPadding);

    auto* logo = new QLabel;
    logo->setPixmap(QIcon(":/app/pagiseal.svg").pixmap(QSize(88, 88), devicePixelRatioF()));
    layout->addWidget(logo, 0, Qt::AlignHCenter);
    auto* open = new QPushButton(tr("PDF を開く"));
    open->setObjectName("primary");
    open->setMinimumHeight(56);
    open->setFixedWidth(440);
    connect(open, &QPushButton::clicked, this, &MainWindow::chooseFiles);
    layout->addWidget(open, 0, Qt::AlignHCenter);
    auto* makers = new QHBoxLayout;
    makers->addStretch();
    const std::pair<QString, std::function<void()>> ways[] = {{tr("写真や Word から作る"), [this] { chooseSources(); }}, {tr("白紙から作る"), [this] { m_blankPdf->trigger(); }}};
    for (const auto& [text, run] : ways) {
        auto* button = new QPushButton(text);
        button->setMinimumWidth(215);
        connect(button, &QPushButton::clicked, this, run);
        makers->addWidget(button);
    }
    makers->addStretch();
    makers->setSpacing(10);
    layout->addLayout(makers);
    auto* hint = new QLabel(tr("この画面に PDF や写真、Word などのファイルを置いても開けます"));
    hint->setAlignment(Qt::AlignHCenter);
    layout->addWidget(hint);
    layout->addSpacing(theme::kPadding);
    m_recentList = new RecentList;
    connect(m_recentList, &RecentList::chosen, this, &MainWindow::openFile);
    layout->addWidget(m_recentList);
    // 横は真ん中、縦は一覧の分だけ広がる。画面が低いときは、一覧の中でスクロールする
    auto* middle = new QHBoxLayout;
    middle->addStretch();
    middle->addWidget(box, 100);
    middle->addStretch();
    outer->addStretch();
    outer->addLayout(middle);
    outer->addStretch();
    return page;
}

void MainWindow::refreshWelcome()
{
    m_recentMenu->clear();
    const QStringList files = recentFiles();
    m_recentMenu->setEnabled(!files.isEmpty());
    const QVariantMap times = QSettings().value("recent/times").toMap();
    QList<RecentFile> rows;
    for (const QString& path : files)
        rows.append({path, times.value(path).toDateTime()});
    m_recentList->setFiles(rows);
    if (files.isEmpty())
        return;
    for (const QString& path : files) {
        const QFileInfo info(path);
        QString label = info.fileName();
        m_recentMenu->addAction(label.replace(u'&', "&&"), this, [this, path] { openFile(path); })->setToolTip(path);
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("この一覧を消す"), this, [this] {
        QSettings().remove("recent");
        refreshWelcome();
    });
}

QStringList MainWindow::recentFiles() const
{
    QStringList files = QSettings().value("recent/files").toStringList();
    files.removeIf([](const QString& f) { return !QFileInfo::exists(f); });
    return files;
}

// 次に開いたときに続きから読めるよう、ページも覚える
void MainWindow::remember(const DocumentTab* tab)
{
    if (!tab->isOpen() || tab->path() == guideFile())
        return;
    QSettings settings;
    QStringList files = settings.value("recent/files").toStringList();
    QVariantMap pages = settings.value("recent/pages").toMap(), times = settings.value("recent/times").toMap(), views = settings.value("recent/views").toMap();
    files.removeAll(tab->path());
    files.prepend(tab->path());
    while (files.size() > kRecentLimit) {
        const QString old = files.takeLast();
        pages.remove(old);
        times.remove(old);
        views.remove(old);
    }
    times[tab->path()] = QDateTime::currentDateTime();
    pages[tab->path()] = tab->view()->currentPage();
    views[tab->path()] = tab->view()->look();
    settings.setValue("recent/files", files);
    settings.setValue("recent/pages", pages);
    settings.setValue("recent/times", times);
    settings.setValue("recent/views", views);
}

// ---- ファイル

void MainWindow::chooseFiles()
{
    const QString folder = QSettings().value("window/folder").toString();
    openFiles(QFileDialog::getOpenFileNames(this, tr("PDF を開く"), folder, tr("PDF ファイル (*.pdf)")));
}

void MainWindow::chooseSources()
{
    const QStringList images = imageFilter().section(u'(', 1).chopped(1).split(u' '), documents = officeFilter().section(u'(', 1).chopped(1).split(u' ');
    const QString all = tr("写真や文書") + " (" + (images + documents).join(u' ') + ')';
    openFiles(QFileDialog::getOpenFileNames(this, tr("PDF にするファイルを選ぶ"), QSettings().value("window/folder").toString(), all + ";;" + imageFilter() + ";;" + officeFilter()));
}

// PDF はそのまま開き、画像と文書は PDF にしてから開く
void MainWindow::openFiles(const QStringList& files)
{
    QStringList images, documents;
    for (const QString& file : files)
        if (isImageFile(file))
            images << file;
        else if (officeFor(file) != OfficeApp::None)
            documents << file;
        else
            openFile(file);
    if (!images.isEmpty())
        combineFiles(images);
    if (!documents.isEmpty())
        officeToPdf(tools(), documents);
}

// 使い方ガイドを開く。利用者の書類ではないので、次に開くフォルダは変えない
void MainWindow::addOrShow(const QString& path)
{
    if (!showOpened(path))
        addTab(path);
}

bool MainWindow::showOpened(const QString& path)
{
    for (MainWindow* window : std::as_const(s_windows))
        for (int i = 0; i < window->m_tabs->count(); ++i)
            if (samePath(static_cast<DocumentTab*>(window->m_tabs->widget(i))->path(), path)) {
                window->m_tabs->setCurrentIndex(i);
                if (window != latest())
                    window->bringToFront();
                return true;
            }
    return false;
}

void MainWindow::openFile(const QString& given)
{
    const QFileInfo info(given);
    const QString path = info.absoluteFilePath();
    if (showOpened(path)) {
        if (MainWindow* window = latest())
            window->checkOutside(); // 開いている PDF の上に新しく作ったときなど
        return;
    }
    if (!info.isFile()) {
        QMessageBox::warning(this, tr("開けませんでした"), tr("ファイルが見つかりません。\n%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    QSettings().setValue("window/folder", info.absolutePath());
    addTab(path);
}

DocumentTab* MainWindow::addTab(const QString& path)
{
    auto* tab = new DocumentTab(m_context, path);
    tab->setStartPage(QSettings().value("recent/pages").toMap().value(path).toInt());
    tab->setStartLook(QSettings().value("recent/views").toMap().value(path).toString());
    adopt(tab);
    return tab;
}

// このウィンドウのタブにする。新しく開いたときと、ほかのウィンドウから移ってきたとき
void MainWindow::adopt(DocumentTab* tab)
{
    auto* link = new QObject(this);
    m_links.insert(tab, link);
    tab->setSidebarVisible(!isFullScreen() && m_sidebar->isChecked());
    tab->view()->marks()->setAuthor(StampLibrary::profile().name);
    m_pages->attach(tab, link);
    m_editBar->attach(tab->view(), link);
    connect(tab->view()->editing(), &EditLayer::signatureChosen, link, [this](int page, const pdf::Field& f) { signField(tools(), page, f); });
    connect(tab, &DocumentTab::stateChanged, link, [this] { updateState(); });
    connect(tab, &DocumentTab::textEdited, link, [this](bool overlaps, bool) {
        statusBar()->showMessage(overlaps ? tr("直した文字が、後ろの文字に重なっています。文字を減らすか、［元に戻す］を押してください")
                                          : tr("直した文字が、紙からはみ出しています。文字を減らすか、［元に戻す］を押してください"), 15000);
    });
    connect(tab, &DocumentTab::editFailed, link, [this](const QString& detail) {
        QMessageBox::warning(this, tr("変更できませんでした"), detail);
    });
    connect(tab->view()->marks(), &MarkLayer::stamped, link, [this](const QString& id) {
        if (const auto s = m_stamps->find(id); s && s->uses("serial"))
            StampLibrary::setNextSerial(id, StampLibrary::nextSerial(id) + 1);
    });
    connect(tab->view(), &PageView::repeatRequested, link, [this] { repeatMark(); });
    connect(tab->view()->marks(), &MarkLayer::toolChanged, link, [this] { followView(); });
    connect(tab->view()->editing(), &EditLayer::modeChanged, link, [this] { followView(); });
    connect(tab->view(), &PageView::handToolChanged, link, [this](bool on) { m_hand->setChecked(on); });
    connect(tab->view()->marks(), &MarkLayer::toolChanged, link, [this] { statusBar()->clearMessage(); });
    connect(tab->view()->marks(), &MarkLayer::selectionChanged, link, [this] { updateState(); });
    connect(tab, &DocumentTab::opened, link, [this, tab] {
        remember(tab);
        updateState();
    });
    connect(tab, &DocumentTab::failed, link, [this, tab](const QString& detail) {
        const QString path = tab->path();
        release(tab);
        m_tabs->removeTab(m_tabs->indexOf(tab));
        tab->deleteLater();
        updateState();
        QMessageBox box(QMessageBox::Warning, tr("開けませんでした"),
                        tr("「%1」を開けませんでした。\nPDF ではないか、直せないほど壊れています。").arg(QFileInfo(path).fileName()),
                        QMessageBox::Ok, this);
        box.setDetailedText(detail);
        box.exec();
    });
    connect(tab->view(), &PageView::pageChanged, link, [this] { updatePage(); });
    connect(tab->view(), &PageView::zoomChanged, link, [this] { updateState(); });
    connect(tab->view(), &PageView::historyChanged, link, [this] { updateState(); });
    connect(tab->view(), &PageView::selectionChanged, link, [this] { updateState(); });
    connect(tab->view(), &PageView::linkActivated, link, [this](const QString& uri) { confirmLink(uri); });

    QString title = QFileInfo(tab->path()).fileName();
    const int index = m_tabs->addTab(tab, title.replace(u'&', "&&"));
    m_tabs->setCurrentIndex(index);
    updateState();
}

void MainWindow::release(DocumentTab* tab)
{
    QObject* link = m_links.take(tab);
    if (!link)
        return;
    // 今の処理の途中で呼ばれることがあるので、消すのはあとにする
    for (QObject* sender : std::initializer_list<QObject*>{tab, tab->view(), tab->view()->marks(), tab->view()->editing(), tab->thumbnails()})
        sender->disconnect(link);
    link->deleteLater();
}

bool MainWindow::confirmClose(DocumentTab* tab)
{
    if (tab->isOpen())
        tab->view()->finishInput();
    // 入力を確定した直後の変更は、まだ裏で反映している途中のことがある。終わるのを待ってから、変更の有無を調べる
    if (tab->isOpen())
        tab->perform([](pdf::Document&) {});
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    if (!tab->isModified())
        return true;
    m_tabs->setCurrentWidget(tab);
    QMessageBox box(QMessageBox::Question, tr("保存"), tr("「%1」の変更を保存しますか？").arg(QFileInfo(tab->path()).fileName()), QMessageBox::NoButton, this);
    const QPushButton* yes = box.addButton(tr("保存する"), QMessageBox::AcceptRole);
    const QPushButton* no = box.addButton(tr("保存しない"), QMessageBox::DestructiveRole);
    box.setEscapeButton(box.addButton(tr("やめる"), QMessageBox::RejectRole));
    box.exec();
    return box.clickedButton() == no || (box.clickedButton() == yes && save(tab, false));
}

bool MainWindow::closeTab(int index)
{
    auto* tab = qobject_cast<DocumentTab*>(m_tabs->widget(index));
    if (!tab || !confirmClose(tab))
        return false;
    remember(tab);
    release(tab);
    m_tabs->removeTab(m_tabs->indexOf(tab));
    noteClosed(tab->path());
    delete tab;
    for (MainWindow* window : std::as_const(s_windows))
        window->refreshWelcome();
    updateState();
    return true;
}

void MainWindow::noteClosed(const QString& path)
{
    if (path == guideFile())
        return;
    s_closed.removeAll(path);
    s_closed.append(path);
    while (s_closed.size() > kRecentLimit)
        s_closed.removeFirst();
}

void MainWindow::reopenClosed()
{
    while (!s_closed.isEmpty()) {
        const QString path = s_closed.takeLast();
        if (!QFileInfo(path).isFile())
            continue; // 閉じたあとに消えたか、名前が変わった
        openFile(path);
        return;
    }
    statusBar()->showMessage(tr("もう一度開けるタブはありません"), 4000);
}

// ファイルを読み直す。見ていた場所と見え方は、そのまま残す
void MainWindow::reload(DocumentTab* tab)
{
    const int index = m_tabs->indexOf(tab);
    if (index < 0 || tab->isBusy() || findChild<SlideShow*>())
        return;
    const QString path = tab->path();
    if (!QFileInfo(path).isFile()) {
        QMessageBox::warning(this, tr("読み直す"), tr("ファイルが見つかりません。\n%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    m_reader->stop();
    auto* fresh = new DocumentTab(m_context, path);
    if (tab->isOpen()) {
        fresh->setStartPage(tab->view()->currentPage());
        fresh->setStartLook(tab->view()->look());
    }
    if (tab == currentTab()) {
        m_markBar->setView(nullptr);
        m_editBar->setView(nullptr);
    }
    release(tab);
    m_tabs->removeTab(index);
    delete tab;
    adopt(fresh);
    m_tabs->tabBar()->moveTab(m_tabs->indexOf(fresh), index);
}

// 今のタブのファイルを、ほかのアプリが書き換えていたら、読み直すか聞く。同じ変更については 1 度だけ
void MainWindow::checkOutside()
{
    const QPointer<DocumentTab> tab = currentTab();
    if (!tab || !tab->isOpen() || tab->isBusy() || QApplication::activeModalWidget() || findChild<SlideShow*>())
        return;
    if (!tab->changedOutside())
        return;
    // 書き込んでいる途中のファイルは読まない。落ち着いてから、もう一度調べる
    if (QFileInfo(tab->path()).lastModified().msecsTo(QDateTime::currentDateTime()) < 1000) {
        QTimer::singleShot(1100, this, &MainWindow::checkOutside);
        return;
    }
    if (!tab->askOutsideOnce())
        return;
    QMessageBox box(QMessageBox::Question, tr("読み直す"),
                    tr("「%1」は、開いたあとに、ほかのアプリで変更されています。\n新しい内容を読み直しますか？").arg(QFileInfo(tab->path()).fileName())
                        + (tab->isModified() ? tr("\n\n読み直すと、PagiSeal でまだ保存していない変更は失われます。") : QString()),
                    QMessageBox::NoButton, this);
    const QPushButton* yes = box.addButton(tr("読み直す"), QMessageBox::AcceptRole);
    QPushButton* no = box.addButton(tr("このまま見る"), QMessageBox::RejectRole);
    box.setEscapeButton(no);
    if (tab->isModified())
        box.setDefaultButton(no);
    box.exec();
    if (tab && box.clickedButton() == yes)
        reload(tab);
}

// 利用者が自分で読み直すとき
void MainWindow::reloadCurrent()
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    tab->view()->finishInput();
    tab->perform([](pdf::Document&) {});
    if (tab->isModified() && !confirm(this, tr("読み直す"), tr("まだ保存していない変更は失われます。ファイルを読み直しますか？"), tr("読み直す")))
        return;
    reload(tab);
}

// エクスプローラーなどで、ファイルのある場所を開く
void MainWindow::showFolder(const QString& path)
{
#ifdef Q_OS_WIN
    if (QFileInfo::exists(path)) {
        QProcess explorer;
        explorer.setProgram("explorer.exe");
        explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(path))); // 名前に空白やカンマがあっても、正しく渡す
        if (explorer.startDetached())
            return;
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
}

bool MainWindow::save(DocumentTab* tab, bool askName)
{
    QString path = tab->path();
    if (!askName && tab->changedOutside()) {
        QMessageBox box(QMessageBox::Warning, tr("保存"),
                        tr("開いたあとに、ほかのアプリがこのファイルを変更しています。\n上書きすると、その変更は失われます。"), QMessageBox::NoButton, this);
        const QPushButton* other = box.addButton(tr("別の名前で保存"), QMessageBox::AcceptRole);
        const QPushButton* over = box.addButton(tr("上書きする"), QMessageBox::DestructiveRole);
        box.addButton(tr("やめる"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == other)
            askName = true;
        else if (box.clickedButton() != over)
            return false;
    }
    if (askName) {
        path = QFileDialog::getSaveFileName(this, tr("名前を付けて保存"), path, tr("PDF ファイル (*.pdf)"));
        if (path.isEmpty())
            return false;
        if (QFileInfo(path).suffix().isEmpty())
            path += ".pdf";
        for (const MainWindow* window : std::as_const(s_windows))
            for (const DocumentTab* other : window->m_links.keys())
                if (other != tab && samePath(other->path(), path)) {
                    QMessageBox::warning(this, tr("保存"), tr("そのファイルは別のタブで開いています。違う名前にしてください"));
                    return false;
                }
    }
    statusBar()->showMessage(tr("保存しています…"));
    const QString error = tab->save(path);
    statusBar()->clearMessage();
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("保存できませんでした"), tr("元のファイルは変えていません。\n%1").arg(error));
        return false;
    }
    if (path != tab->path())
        tab->setPath(path);
    remember(tab);
    updateState();
    statusBar()->showMessage(tr("保存しました"), 4000);
    return true;
}

void MainWindow::exportCopy(const QString& title, const QString& suffix, const pdf::SaveOptions& options)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    if (tab->info() && tab->info()->signedDocument 
        && QMessageBox::question(this, title, tr("この PDF には電子署名があります。\n新しく作るファイルでは、署名が無効になります（元のファイルはそのまま残ります）。\n\n続けますか？")) != QMessageBox::Yes)
        return;
    const QFileInfo original(tab->path());
    QString path = QFileDialog::getSaveFileName(this, title, original.absolutePath() + '/' + original.completeBaseName() + suffix + ".pdf", tr("PDF ファイル (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    for (const MainWindow* window : std::as_const(s_windows))
        for (const DocumentTab* other : window->m_links.keys())
            if (QFileInfo(other->path()) == QFileInfo(path)) {
                QMessageBox::warning(this, title, tr("開いているファイルとは違う名前にしてください"));
                return;
            }
    statusBar()->showMessage(tr("保存しています…"));
    const QString error = tab->perform([path, options](pdf::Document& d) { d.exportTo(toPath(path), options); });
    statusBar()->clearMessage();
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("保存できませんでした"), error);
        return;
    }
    const QLocale locale;
    const qint64 before = original.size(), after = QFileInfo(path).size();
    statusBar()->showMessage(tr("保存しました：%1（%2）").arg(QFileInfo(path).fileName(), locale.formattedDataSize(after)), 10000);
    if (options.subsetFonts) // 小さくする保存では、どれだけ変わったかを知らせる
        QMessageBox::information(this, title, after < before ? tr("%1 を保存しました。\n\n%2 → %3（%4% 小さくなりました）")
                                                                   .arg(QFileInfo(path).fileName(), locale.formattedDataSize(before), locale.formattedDataSize(after)).arg(100 - after * 100 / std::max<qint64>(1, before))
                                                             : tr("%1 を保存しました。\n\nこの PDF は、もともと十分に小さいため、これ以上は小さくなりませんでした。").arg(QFileInfo(path).fileName()));
}

void MainWindow::combineFiles(const QStringList& files)
{
    CombineDialog dialog(m_context, this);
    dialog.addFiles(files);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString folder = files.isEmpty() ? QSettings().value("window/folder").toString() : QFileInfo(files[0]).absolutePath();
    QString path = QFileDialog::getSaveFileName(this, tr("まとめた PDF を保存"), folder + '/' + (files.size() == 1 ? QFileInfo(files[0]).completeBaseName() : tr("まとめ")) + ".pdf", tr("PDF ファイル (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    if (dialog.combine(path))
        openFile(path);
}

void MainWindow::showProperties()
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    pdf::Properties current;
    if (const QString error = tab->perform([&](pdf::Document& d) { current = pdf::properties(d); }); !error.isEmpty())
        return;
    const auto edited = askProperties(this, current);
    if (edited && (edited->title != current.title || edited->author != current.author || edited->subject != current.subject || edited->keywords != current.keywords))
        tab->worker()->edit([p = *edited](pdf::Document& d) { pdf::setProperties(d, p); });
}

void MainWindow::offerRecovery()
{
    const std::vector<Recovery::Item> items = Recovery::leftovers();
    if (items.empty())
        return;
    QStringList names;
    for (const Recovery::Item& item : items)
        names << tr("・%1（%2）").arg(QFileInfo(item.original).fileName(), item.when.toString("yyyy/MM/dd HH:mm"));
    QMessageBox box(QMessageBox::Question, tr("編集中の内容"), tr("前回、保存せずに終わった編集の内容が残っています。復元しますか？\n\n%1").arg(names.join(u'\n')), QMessageBox::NoButton, this);
    const QPushButton* restore = box.addButton(tr("復元する"), QMessageBox::AcceptRole);
    const QPushButton* discard = box.addButton(tr("消す"), QMessageBox::DestructiveRole);
    box.setEscapeButton(box.addButton(tr("あとで決める"), QMessageBox::RejectRole));
    box.exec();
    if (box.clickedButton() != restore && box.clickedButton() != discard)
        return;
    for (const Recovery::Item& item : items) {
        if (box.clickedButton() == restore) {
            // 元のファイルは上書きせず、隣に別の名前で置く
            const QFileInfo original(item.original);
            const QString folder = QFileInfo(original.absolutePath()).isWritable() ? original.absolutePath() : QDir::homePath();
            QString path;
            for (int i = 1; path.isEmpty() || QFile::exists(path); ++i)
                path = folder + '/' + original.completeBaseName() + tr("（復元%1）").arg(i == 1 ? QString() : QString::number(i)) + ".pdf";
            if (!QFile::copy(item.file, path)) {
                QMessageBox::warning(this, tr("編集中の内容"), tr("復元したファイルを書き込めませんでした。\n%1").arg(QDir::toNativeSeparators(path)));
                continue;
            }
            openFile(path);
        }
        Recovery::remove(item);
    }
}

// ---- 印鑑と書き込み

void MainWindow::startStamping(const stamp::StampTemplate& s)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen()) {
        QMessageBox::information(this, tr("印鑑"), tr("先に PDF を開いてください"));
        return;
    }
    tab->view()->finishInput();
    tab->view()->marks()->setAuthor(StampLibrary::profile().name);
    const QString file = QFileInfo(tab->path()).completeBaseName();
    // 日時は押すたびに取り直す。連番は stamped のときに進める
    tab->view()->marks()->setStamp(s, [this, file, id = s.id] { return m_stampPanel->values(file, id); }, m_stampPanel->keepStamping());
    m_stamps->use(s.id);
    statusBar()->showMessage(tr("紙面をクリックすると「%1」を押します（Esc でやめる）").arg(s.name), 8000);
    tab->view()->setFocus();
}

void MainWindow::addSeam(const stamp::StampTemplate& s)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen() || tab->view()->pageCount() < 2) {
        QMessageBox::information(this, tr("割印"), tr("割印は、2 ページ以上ある PDF で使えます"));
        return;
    }
    const int count = tab->view()->pageCount();
    const std::vector<int> pages = askPages(this, tr("割印"), tr("となり合うページの境目に、半分ずつ押します。対象のページ："), QStringLiteral("1-%1").arg(count), count);
    if (pages.size() < 2)
        return;
    tab->view()->marks()->setAuthor(StampLibrary::profile().name);
    tab->view()->marks()->addSeam(s, m_stampPanel->values(QFileInfo(tab->path()).completeBaseName(), s.id), pages, tab->info()->sizes, 0.5);
    m_stamps->use(s.id);
}

void MainWindow::repeatMark()
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen() || !tab->view()->marks()->selected())
        return;
    const int count = tab->view()->pageCount();
    const std::vector<int> pages = askPages(this, tr("ほかのページにも置く"), tr("同じ場所に置くページ："), QStringLiteral("1-%1").arg(count), count);
    if (!pages.empty())
        tab->view()->marks()->repeatSelected(pages);
}

void MainWindow::printCurrent()
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    tab->view()->finishInput();
    printDocument(tools());
}

void MainWindow::readAloud()
{
    if (m_reader->isReading()) {
        m_reader->stop();
        return;
    }
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    if (const QString problem = m_reader->start(tab); !problem.isEmpty())
        showInfo(this, tr("読み上げ"), problem);
}

// ---- 表示

void MainWindow::setLayoutOptions(const std::function<void(LayoutOptions&)>& change)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen())
        return;
    LayoutOptions options = tab->view()->options();
    change(options);
    tab->view()->setOptions(options);
    updateState();
}

void MainWindow::toggleFullScreen()
{
    const bool full = !isFullScreen();
    for (int i = 0; i < m_tabs->count(); ++i)
        static_cast<DocumentTab*>(m_tabs->widget(i))->setSidebarVisible(!full && m_sidebar->isChecked());
    setWindowState(windowState() ^ Qt::WindowFullScreen);
    setChromeVisible();
    m_fullScreen->setChecked(full);
    if (full)
        showScreenHint();
}

// 全画面ではメニューもボタンも見えなくなるので、戻り方をしばらく出しておく
void MainWindow::showScreenHint()
{
    m_screenHint->show();
    m_screenHint->raise();
    placeScreenHint();
    auto* timer = m_screenHint->findChild<QTimer*>();
    if (!timer) {
        timer = new QTimer(m_screenHint);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, m_screenHint, &QWidget::hide);
    }
    timer->start(kScreenHintTime);
}

void MainWindow::placeScreenHint()
{
    QFont large = font();
    large.setPointSizeF(large.pointSizeF() * 1.4);
    m_screenHint->setFont(large);
    m_screenHint->adjustSize();
    m_screenHint->move((centralWidget()->width() - m_screenHint->width()) / 2, 36);
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    if (m_screenHint && m_screenHint->isVisible())
        QTimer::singleShot(0, this, &MainWindow::placeScreenHint);
}

void MainWindow::startSlideShow()
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen() || findChild<SlideShow*>())
        return;
    PageView* view = tab->view();
    view->finishInput();
    m_reader->stop();
    auto* show = new SlideShow(tab->worker(), view->pageCount(), view->currentPage(), view->options().rotation, this);
    connect(show, &SlideShow::finished, view, [view](int page) {
        if (page != view->currentPage())
            view->goToPage(page); // 見終わったページから続けられるようにする
        view->setFocus();
    });
    connect(tab, &QObject::destroyed, show, &QWidget::close);
    show->setGeometry(screen()->geometry()); // PagiSeal を置いている画面に出す
    show->showFullScreen();
    show->activateWindow();
    show->setFocus();
}

void MainWindow::confirmLink(const QString& uri)
{
    const QUrl url(uri);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != "http" && scheme != "https" && scheme != "mailto")) {
        QMessageBox::information(this, tr("リンク"), tr("安全のため、このリンクは開きません。\n%1").arg(uri));
        return;
    }
    QMessageBox box(QMessageBox::Question, tr("リンク"), tr("このリンクを開きますか？\n\n%1").arg(uri), QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    const QPushButton* open = box.addButton(tr("開く"), QMessageBox::AcceptRole);
    box.addButton(tr("やめる"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() == open)
        QDesktopServices::openUrl(url);
}

void MainWindow::showAbout()
{
    AboutDialog(this).exec();
}

// ---- 状態

void MainWindow::updateState()
{
    DocumentTab* tab = currentTab();
    const bool open = tab && tab->isOpen();
    m_stack->setCurrentIndex(m_tabs->count() > 0 ? 1 : 0);
    setChromeVisible();
    for (QAction* a : m_documentActions)
        a->setEnabled(open);
    m_close->setEnabled(tab != nullptr);
    m_toNewWindow->setEnabled(m_tabs->count() > 1);
    m_copy->setEnabled(open && (tab->view()->hasSelection() || tab->view()->marks()->selected()));
    m_unprotect->setEnabled(open && tab->info()->encrypted);
    m_repeat->setEnabled(open && tab->view()->marks()->selected());
    m_hand->setChecked(open && tab->view()->handTool());
    m_save->setEnabled(open && tab->isModified());
    m_undo->setEnabled(open && tab->state().canUndo);
    m_redo->setEnabled(open && tab->state().canRedo);
    m_markBar->setView(open ? tab->view() : nullptr);
    m_editBar->setView(open ? tab->view() : nullptr);
    m_back->setEnabled(open && tab->view()->canGoBack());
    m_forward->setEnabled(open && tab->view()->canGoForward());
    m_pageInput->setEnabled(open);
    m_zoomInput->setEnabled(open);
    updateTitles();

    QString notice;
    if (open) {
        const PageView* view = tab->view();
        m_zoomInput->setEditText(QStringLiteral("%1%").arg(std::lround(view->zoom() * 100)));
        m_fitWidth->setChecked(view->fit() == Fit::Width);
        m_fitPage->setChecked(view->fit() == Fit::Page);
        for (QAction* a : m_spreads->actions())
            a->setChecked(a->data().toInt() == int(view->options().spread));
        m_rightToLeft->setChecked(view->options().rightToLeft);
        m_rightToLeft->setEnabled(view->options().spread != Spread::Single);
        if (tab->info()->signedDocument)
            notice = tr("電子署名のある PDF です（［守る・署名］の［署名を確かめる］で確認できます）");
        else if (tab->info()->unsupportedForm)
            notice = tr("対応していない形式（XFA）のフォームです。入力できないか、正しく表示されないことがあります");
        else if (tab->info()->repaired)
            notice = tr("ファイルが壊れていたため、直して表示しています。元のファイルは変えていません");
    } else {
        m_zoomInput->setEditText({});
    }
    m_noticeLabel->setText(notice);
    updatePage();
    updateInfo();
}

void MainWindow::updateInfo()
{
    const DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen()) {
        m_info->clear();
        return;
    }
    const auto& info = *tab->info();
    const QFileInfo file(tab->path());
    const std::pair<QString, QString> rows[] = {
        {tr("ファイル"), file.fileName()},
        {tr("ページの数"), tr("%1 ページ").arg(tab->view()->pageCount())},
        {tr("ファイルの大きさ"), QLocale().formattedDataSize(file.size(), 1, QLocale::DataSizeTraditionalFormat)},
        {tr("電子署名"), info.signedDocument ? tr("あり") : tr("なし")},
        {tr("パスワード"), info.encrypted ? tr("あり") : tr("なし")},
        {tr("保存"), tab->isModified() ? tr("まだ保存していない変更があります") : tr("変更はありません")}};
    QString text;
    for (const auto& [name, value] : rows)
        text += QStringLiteral("<p style='line-height:130%'><span style='color:%1'>%2</span><br>%3</p>").arg(theme::colors().mutedText.name(), name, value.toHtmlEscaped());
    m_info->setText(text);
}

// 保存していない変更があるタブには印を付ける
void MainWindow::updateTitles()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        const auto* tab = static_cast<DocumentTab*>(m_tabs->widget(i));
        QString title = QFileInfo(tab->path()).fileName();
        m_tabs->setTabText(i, (tab->isModified() ? QStringLiteral("● ") : QString()) + title.replace(u'&', "&&"));
        m_tabs->setTabToolTip(i, QDir::toNativeSeparators(tab->path()));
    }
    const DocumentTab* tab = currentTab();
    setWindowTitle(!tab ? QStringLiteral("PagiSeal")
                        : (tab->isModified() ? QStringLiteral("● ") : QString()) + QFileInfo(tab->path()).fileName() + QStringLiteral(" — PagiSeal"));
}

void MainWindow::updatePage()
{
    const DocumentTab* tab = currentTab();
    if (!tab || !tab->isOpen()) {
        m_pageInput->clear();
        m_pageTotal->clear();
        m_paperLabel->clear();
        return;
    }
    const PageView* view = tab->view();
    const int page = view->currentPage();
    m_pageInput->setText(QString::number(page + 1));
    m_pageTotal->setText(tr("/ %1 ページ").arg(view->pageCount()));
    m_paperLabel->setText(paperName(tab->info()->sizes[size_t(page)]));
    m_previous->setEnabled(page > 0);
    m_next->setEnabled(page < view->pageCount() - 1);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    for (int i = 0; i < m_tabs->count(); ++i)
        if (!confirmClose(static_cast<DocumentTab*>(m_tabs->widget(i)))) {
            event->ignore();
            return;
        }
    for (int i = m_tabs->count() - 1; i >= 0; --i) {
        const auto* tab = static_cast<DocumentTab*>(m_tabs->widget(i));
        remember(tab);
        noteClosed(tab->path());
    }
    if (!isFullScreen())
        QSettings().setValue("window/geometry", saveGeometry());
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event)
{
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile()) {
            // 紙面に落とした画像は、その場所に貼る
            try {
                DocumentTab* tab = currentTab();
                if (tab && tab->isOpen() && tab->view()->dropPicture(url.toLocalFile(), tab->view()->viewport()->mapFrom(this, event->position().toPoint())))
                    continue;
            } catch (const std::exception& e) {
                QMessageBox::warning(this, tr("画像を貼る"), QString::fromUtf8(e.what()));
                continue;
            }
            files << url.toLocalFile();
        }
    event->acceptProposedAction();
    if (!files.isEmpty()) // 設定の画面を出している間、ファイルを引いてきたアプリを待たせない
        QTimer::singleShot(0, this, [this, files] { openFiles(files); });
}

void MainWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::PaletteChange && m_panel)
        refreshIcons();
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && s_windows.removeAll(this) > 0)
        s_windows.append(this);
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && m_panel)
        QTimer::singleShot(200, this, &MainWindow::checkOutside);
    if (event->type() == QEvent::WindowStateChange && m_panel)
        setChromeVisible();
    QMainWindow::changeEvent(event);
}

} // namespace pagiseal::app
