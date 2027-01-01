#pragma once

#include "app/DocumentWorker.h"

#include <QDateTime>
#include <QStackedWidget>
#include <QTimer>

#include <memory>

class QLabel;
class QLineEdit;
class QSplitter;
class QTabWidget;

namespace pagiseal::app {

class MarkPanel;
class OutlinePanel;
class PageView;
class Recovery;
class SearchPanel;
class ThumbnailPanel;

// 1 つの PDF の画面（左の一覧と紙面）
class DocumentTab : public QStackedWidget {
    Q_OBJECT
public:
    DocumentTab(const pdf::Context& context, const QString& path, QWidget* parent = nullptr);
    ~DocumentTab() override;

    QString path() const { return m_path; }
    void setPath(const QString& path); // 別の名前で保存したとき
    DocumentWorker* worker() const { return m_worker; }
    const EditState& state() const { return m_state; }
    void setModified() { m_restored = true; } // 復元した内容は、保存するまで変更ありとして扱う
    bool isModified() const { return m_state.modified || m_restored; }
    // 保存が終わるまで待つ。失敗したら理由を返す（成功なら空）
    QString save(const QString& path);
    // 今の内容を書き出し、終わるまで待つ。失敗したら理由を返す
    QString writeCopy(const QString& path);
    // 文書を変えない処理を裏で行い、終わるまで待つ。失敗したら理由を返す
    QString perform(std::function<void(pdf::Document&)> task);
    bool changedOutside() const; // 開いたあとに、ほかのアプリがファイルを書き換えた
    QString password() const;
    bool isBusy() const { return m_busy; } // 保存などの終わりを待っている
    bool isOpen() const { return m_info != nullptr; }
    const DocumentInfo* info() const { return m_info.get(); }
    PageView* view() const { return m_view; }
    ThumbnailPanel* thumbnails() const { return m_thumbnails; }
    OutlinePanel* outline() const { return m_outline; }
    void showOutline();

    void setSidebarVisible(bool visible);
    void showSearch();
    void findStep(int direction);
    void setStartPage(int page) { m_startPage = page; }
    void setStartLook(const QString& look) { m_startLook = look; } // 前に見ていたときの、拡大率や並べ方
    bool askOutsideOnce(); // 外で変わったことを、まだ聞いていなければ true

signals:
    void opened();
    void stateChanged();
    void editFailed(const QString& detail);
    void textEdited(bool overlaps, bool outside);
    void failed(const QString& detail);

protected:
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void fitSidebar();
    QWidget* buildPasswordPage();
    void documentEdited(std::shared_ptr<const DocumentInfo> info, bool pagesChanged);
    void noteFile();
    void writeReply(int page, const pdf::MarkInfo& mark);
    void backUp();
    QString waitFor(const std::function<void()>& start);
    void showDocument(std::shared_ptr<const DocumentInfo> info);
    void requestThumbnails();

    const pdf::Context& m_context;
    QString m_path;
    EditState m_state;
    bool m_restored = false;
    bool m_busy = false; // 保存の終わりを待っている
    QDateTime m_fileTime;
    qint64 m_fileSize = 0;
    std::unique_ptr<Recovery> m_recovery;
    QTimer m_backupTimer;
    std::shared_ptr<const DocumentInfo> m_info;
    int m_startPage = 0;
    QString m_startLook;
    QDateTime m_askedTime;
    int m_searchId = 0;
    std::vector<int> m_viewThumbnails;
    std::vector<int> m_requested;

    QLabel* m_loading;
    QLineEdit* m_password;
    QLabel* m_passwordError;
    QSplitter* m_splitter;
    QTabWidget* m_sidebar;
    ThumbnailPanel* m_thumbnails;
    OutlinePanel* m_outline;
    SearchPanel* m_search;
    MarkPanel* m_markList;
    PageView* m_view;
    DocumentWorker* m_worker;
};

} // namespace pagiseal::app
