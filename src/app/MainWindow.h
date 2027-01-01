#pragma once

#include "app/PageView.h"
#include "core/pdf/Document.h"

#include <QMainWindow>

#include <QHash>

#include <functional>

class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTabBar;
class QToolButton;

namespace pagiseal::stamp {
struct StampTemplate;
}

namespace pagiseal::app {

class DocumentTab;
class DocumentTabs;
class EditBar;
class MarkBar;
struct ToolContext;
class Reader;
class RecentList;
class ToolStrip;
class PageActions;
class StampLibrary;
class StampPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    // 上のタブ。選んだものの道具だけを出す
    enum class Mode { View, Mark, Stamp, Content, Form, Pages, Protect };

    explicit MainWindow(const pdf::Context& context);
    ~MainWindow() override;

    // 最後に使っていたウィンドウ。なければ nullptr
    static MainWindow* latest();
    static const QList<MainWindow*>& all() { return s_windows; }
    // 最後に使っていたウィンドウのタブで開く。設定の画面などを出している間は、閉じるまで待つ
    static void openLater(const QStringList& files);
    void bringToFront();
    MainWindow* newWindow();
    // タブを、編集の途中の内容も元に戻す履歴もそのままで移す。target が nullptr なら新しいウィンドウ
    MainWindow* moveTab(DocumentTab* tab, MainWindow* target = nullptr);

    void setMode(Mode mode);
    Mode mode() const { return m_mode; }

    void openFile(const QString& path);
    void openFiles(const QStringList& files); // 画像と文書は、PDF にしてから開く
    void reload(DocumentTab* tab);
    DocumentTab* currentTab() const;
    // 前回、閉じずに終わったものがあれば、復元するか聞く
    void offerRecovery();

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    ToolContext tools();
    // 道具を作る。shortText は、上の列のボタンに出す名前
    QAction* makeTool(const QString& text, const QString& shortText, const QString& icon, void (*run)(const ToolContext&), bool needsDocument = true);
    QAction* addAction(const QString& text, const QString& iconName, const QKeySequence& key,
                       const std::function<void()>& run);
    void buildActions();
    void buildMenus();
    void buildTop();
    void buildModes();
    QWidget* buildPanel();
    void showMode(Mode mode);
    void followView(); // 紙面の側で道具や編集の種類が変わったとき、タブを合わせる
    void updateInfo();
    void setChromeVisible();
    void nameTools();
    void applyToolbars(); // 利用者が決めたボタンの並びと大きさにする
    QStringList planFor(const QString& key) const;
    void savePlan(const QString& key, const QStringList& ids); // はじめの並びと同じなら、設定を消す
    void customize(const QString& key);
    void showStripMenu(const QString& key, const QString& id, const QPoint& position);
    void showTabMenu(int index, const QPoint& position);
    void tabPulledOut(DocumentTab* tab, const QPoint& position);
    void showScreenHint();
    void placeScreenHint();
    static bool showOpened(const QString& path); // すでに開いていれば、そのタブを出す
    QWidget* buildWelcome();
    void refreshWelcome();
    void refreshIcons();

    void chooseFiles();
    void chooseSources(); // PDF にする写真や文書を選ぶ
    void noteClosed(const QString& path);
    void reopenClosed();
    void reloadCurrent();
    void checkOutside();
    void showFolder(const QString& path);
    bool closeTab(int index); // 取りやめたときは false
    bool confirmClose(DocumentTab* tab);
    bool save(DocumentTab* tab, bool askName);
    DocumentTab* addTab(const QString& path);
    void adopt(DocumentTab* tab);
    void release(DocumentTab* tab); // つないだ処理を外す
    void goToPageNumber();
    void startStamping(const stamp::StampTemplate& stamp);
    void addSeam(const stamp::StampTemplate& stamp);
    void repeatMark();
    void updateTitles();
    void combineFiles(const QStringList& files);
    void exportCopy(const QString& title, const QString& suffix, const pdf::SaveOptions& options);
    void showProperties();
    void printCurrent();
    void readAloud();
    void toggleFullScreen();
    void startSlideShow();
    void confirmLink(const QString& uri);
    void showAbout();
    void setLayoutOptions(const std::function<void(LayoutOptions&)>& change);

    QStringList recentFiles() const;
    void remember(const DocumentTab* tab);
    void addOrShow(const QString& path);
    void updateState();
    void updatePage();

    const pdf::Context& m_context;
    QStackedWidget* m_stack;
    DocumentTabs* m_tabs;
    QHash<DocumentTab*, QObject*> m_links; // タブとのつなぎ。消すと、すべて外れる
    static QList<MainWindow*> s_windows; // 使った順。最後が、いちばん新しい
    static QStringList s_closed;         // 閉じたタブのファイル。最後が、いちばん新しい
    RecentList* m_recentList = nullptr;
    QMenu* m_recentMenu = nullptr;
    ToolStrip* m_top = nullptr;
    QWidget* m_topArea = nullptr;
    QWidget* m_modeArea = nullptr;
    QTabBar* m_modeTabs = nullptr;
    QToolButton* m_foldButton = nullptr;
    QLabel* m_screenHint = nullptr;
    struct NamedTool {
        QAction* action;
        QString group;
    };
    std::vector<NamedTool> m_namedTools; // 列に置ける道具のすべて
    struct StripRow {
        QString key, title;
        ToolStrip* strip;
        QStringList defaults;
    };
    std::vector<StripRow> m_strips;
    QStackedWidget *m_modeRows = nullptr, *m_panelPages = nullptr;
    QWidget* m_panel = nullptr;
    QLabel* m_info = nullptr;
    Mode m_mode = Mode::View;
    bool m_changingMode = false;
    QLineEdit* m_pageInput = nullptr;
    QLabel* m_pageTotal = nullptr;
    QComboBox* m_zoomInput = nullptr;
    QLabel* m_paperLabel;
    QLabel* m_noticeLabel;
    QLabel* m_handHint;
    StampLibrary* m_stamps;
    StampPanel* m_stampPanel;
    MarkBar* m_markBar;
    EditBar* m_editBar;
    PageActions* m_pages;
    std::vector<std::pair<QAction*, QString>> m_icons;
    std::vector<QAction*> m_documentActions; // PDF を開いているときだけ使える
    QAction *m_compress, *m_web, *m_guide, *m_protect, *m_unprotect, *m_properties, *m_addBookmark;
    QAction *m_save, *m_saveAs, *m_undo, *m_redo, *m_flatten;
    QAction *m_open, *m_print, *m_close, *m_quit, *m_copy, *m_selectPage, *m_find, *m_findNext, *m_findPrevious;
    QAction *m_previous, *m_next, *m_first, *m_last, *m_back, *m_forward, *m_goTo;
    QAction *m_zoomIn, *m_zoomOut, *m_actual, *m_fitWidth, *m_fitPage, *m_rotateRight, *m_rotateLeft;
    Reader* m_reader;
    QAction* m_readAloud;
    QAction *m_hand, *m_showPanel, *m_repeat, *m_fold, *m_customize, *m_newWindow, *m_toNewWindow, *m_combine;
    QAction *m_blankPdf, *m_reopen, *m_reload, *m_showFolder;
    QAction *m_stampText, *m_stampImage, *m_stampProfile, *m_seam;
    QAction *m_fromOffice, *m_clipboardToPdf, *m_convert, *m_archive, *m_attachments, *m_copyArea, *m_searchFolder, *m_replaceText, *m_insertImage, *m_insertLink, *m_rewrite;
    QAction *m_resizeSheets, *m_detectFields, *m_exportForm, *m_importForm, *m_mergeForm, *m_clearForm, *m_flattenForm;
    QAction *m_redactAreas, *m_redactSelection, *m_redactText, *m_redactPages, *m_applyRedaction, *m_cleanHidden, *m_sign, *m_signatures, *m_certificate;
    QAction *m_ocr, *m_compare, *m_batch;
    QAction *m_sidebar, *m_slideShow, *m_fullScreen, *m_rightToLeft;
    QActionGroup* m_spreads;
};

} // namespace pagiseal::app
