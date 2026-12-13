#pragma once

#include "core/pdf/Document.h"
#include "core/pdf/Form.h"
#include "core/pdf/Images.h"
#include "core/pdf/Marks.h"
#include "core/pdf/TextEditor.h"
#include "core/pdf/TextSearch.h"

#include <QImage>
#include <QObject>
#include <QRectF>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace pagiseal::app {

constexpr int kTileSize = 1024;

struct TileKey {
    int page = 0;
    int scale = 0; // 1 pt あたりの画素数 × 10000
    int rotation = 0;
    int column = 0;
    int row = 0;
    bool operator==(const TileKey&) const = default;
};
size_t qHash(const TileKey& key, size_t seed = 0);

struct DocumentInfo {
    std::vector<pdf::PageSize> sizes;
    std::vector<int> pageIds;
    std::vector<pdf::OutlineItem> outline;
    bool signedDocument = false;
    bool repaired = false;
    bool encrypted = false;
    bool unsupportedForm = false; // 対象外の形式（XFA）のフォーム
};

struct PageText {
    std::vector<pdf::TextChar> chars;
    std::vector<pdf::Link> links;
    std::vector<pdf::MarkInfo> marks;
    std::vector<pdf::Field> fields;
    std::vector<pdf::TextLine> lines;   // 本文を編集しているときだけ
    std::vector<pdf::PageImage> images; // 同じ
};

struct EditState {
    bool canUndo = false;
    bool canRedo = false;
    bool modified = false; // 保存していない変更がある
};

struct SearchHit {
    int page = 0;
    std::vector<fz_quad> quads;
    QString before, match, after; // 一覧に出す前後の文字
};

// 1 つの PDF を受け持つ裏のスレッド。画面からは「今ほしいもの」を伝えるだけで、待たない。
// 結果のシグナルは、受け取る側のスレッドで届く
class DocumentWorker : public QObject {
    Q_OBJECT
public:
    DocumentWorker(const pdf::Context& context, const QString& path, QObject* parent = nullptr);
    ~DocumentWorker() override;

    void open(const QString& password = {});
    // 前の希望は捨てて置き換える。先にあるものほど優先
    void setWantedTiles(std::vector<TileKey> tiles);
    void setWantedText(std::vector<int> pages);
    void setWantedThumbnails(std::vector<int> pages);
    // 新しい検索を始めると、前の検索は止まる。text が空なら止めるだけ
    int search(const QString& text, int firstPage);

    // 次に読むページから、本文の行と画像も調べる
    void setContentWanted(bool on) { m_content = on; }

    QString password() const { return m_password; }

    // 変更は、頼んだ順に必ず行う。1 回の edit が、元に戻すの 1 回分になる。
    // change は裏のスレッドで動くので、画面の部品に触らないこと
    void edit(std::function<void(pdf::Document&)> change);
    void undo();
    void redo();
    // 注釈を置く。できたら markAdded が届く
    void addMark(int page, pdf::Mark mark);
    // ページ全体を box に収まる大きさで描く。終わると slideReady が届く
    void renderSlide(int page, QSize box, int rotation);
    // at を囲む小さな枠（チェック欄など）を探す。頼んだ順に boxFound が届く
    void findBox(int page, QPointF at);
    // 全ページの注釈を、表示の合間に集める。終わると marksCollected が届く
    void collectMarks();
    // 終わると saved か saveFailed が届く
    void save(const QString& path);
    // 文書を変えない処理（書き出しなど）を裏で行う。終わると performed が届く
    void perform(std::function<void(pdf::Document&)> task);
    // 印刷や復元のための写し。終わると copied が届く
    void copyTo(const QString& path);

signals:
    // 内容が変わった。pagesChanged は、ページの数・並び・大きさが変わったとき
    void edited(std::shared_ptr<const pagiseal::app::DocumentInfo> info, bool pagesChanged);
    void editFailed(const QString& detail);
    void markAdded(int page, int id);
    void slideReady(int page, QSize box, const QImage& image); // 描けなければ空の画像
    void boxFound(const QRectF& box); // なければ空
    void textEdited(bool overlaps, bool outside); // 直した文字が、ほかの文字に重なったか、紙からはみ出した
    void marksCollected(const std::vector<std::pair<int, pagiseal::pdf::MarkInfo>>& marks);
    void stateChanged(const pagiseal::app::EditState& state);
    void saved(const QString& path);
    void saveFailed(const QString& detail);
    void performed(const QString& error);
    void copied(const QString& path, const QString& error);
    void opened(std::shared_ptr<const pagiseal::app::DocumentInfo> info);
    void openFailed(bool passwordNeeded, const QString& detail);
    void tileReady(const pagiseal::app::TileKey& key, const QImage& image);
    void textReady(int page, std::shared_ptr<const pagiseal::app::PageText> text);
    void thumbnailReady(int page, const QImage& image);
    void searchResult(int id, const std::vector<pagiseal::app::SearchHit>& hits);
    void searchProgress(int id, int done, int total);

private:
    void run();
    void openDocument();
    void change(const std::function<void(pdf::Document&)>& f);
    std::shared_ptr<DocumentInfo> readInfo();
    void reportState();
    void addTask(std::function<void()> task, bool redraws);
    QImage renderTile(const TileKey& key);
    QImage renderThumbnail(int page);
    std::shared_ptr<const PageText> readText(int page);
    std::vector<SearchHit> searchPage(int page, const pdf::FoldedText& needle);

    std::unique_ptr<pdf::Context> m_context;
    const QString m_path;
    QString m_password;

    std::atomic<bool> m_content = false;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    bool m_openRequested = false;
    std::deque<std::function<void()>> m_tasks; // 変更と保存。表示より先に行う
    std::deque<TileKey> m_tiles;
    std::deque<int> m_text;
    std::deque<int> m_thumbnails;
    TileKey m_current;
    bool m_rendering = false;
    pdf::Cancel m_cancel;
    int m_searchId = 0;
    int m_searchDone = 0;
    int m_searchFirst = 0;
    bool m_searching = false;
    QString m_searchText;
    int m_markPage = -1; // 次に注釈を集めるページ

    std::unique_ptr<pdf::Document> m_document; // 裏のスレッドだけが触る
    std::vector<pdf::PageSize> m_sizes;
    std::vector<int> m_pageIds;
    std::vector<std::pair<int, pdf::MarkInfo>> m_marks;
    std::vector<int> m_revisions{0}; // 履歴の位置ごとの、内容の番号
    int m_lastRevision = 0;
    int m_savedRevision = 0;
    std::thread m_thread;
};

std::filesystem::path toPath(const QString& path);

} // namespace pagiseal::app
