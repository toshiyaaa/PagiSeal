#pragma once

#include "app/DocumentWorker.h"
#include "app/PageLayout.h"
#include "core/stamp/MarkSpec.h"

#include <QAbstractScrollArea>
#include <QCache>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <compare>
#include <functional>
#include <map>
#include <optional>

class QFontComboBox;

namespace pagiseal::app {

class EditLayer;
class InputEdit;
class MarkLayer;
class TextFormatBar;
enum class Tool;

enum class Fit { None, Width, Page };

// PDF の紙面を表示する部分。座標は画面の画素で持ち、拡大率 150% などでもにじまないようにする
class PageView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit PageView(QWidget* parent = nullptr);

    void setDocument(DocumentWorker* worker, std::shared_ptr<const DocumentInfo> info);
    void documentEdited(std::shared_ptr<const DocumentInfo> info, bool pagesChanged);

    MarkLayer* marks() const { return m_marks; }
    EditLayer* editing() const { return m_edit; }
    QSizeF pageSize(int page) const;
    // 文字の入力中なら、書き込みを確定する
    void finishInput();
    void leaveWindow(); // 別のウィンドウに移す前に呼ぶ

    int currentPage() const { return m_page; }
    int pageCount() const { return m_info ? int(m_info->sizes.size()) : 0; }
    double zoom() const { return m_zoom; }
    Fit fit() const { return m_fit; }
    const LayoutOptions& options() const { return m_options; }

    void setZoom(double zoom); // 1.0 が 100%
    void zoomStep(int direction);
    void setFit(Fit fit);
    void setOptions(const LayoutOptions& options);
    // 拡大率・並べ方・向きを、次に開いたときのために 1 つの文字列にする。読み取れない文字列は無視する
    QString look() const;
    void setLook(const QString& look);

    // つかんで動かす。スペースキーを押している間か、ボタンで選んでいる間
    bool handActive() const { return m_handHeld || m_handTool; }
    bool handTool() const { return m_handTool; }
    void setHandTool(bool on);

    void goToPage(int page, float y = 0); // 移動の履歴に残す
    bool canGoBack() const { return !m_back.empty(); }
    bool canGoForward() const { return !m_forward.empty(); }
    void goBack();
    void goForward();

    void setMatches(const std::vector<SearchHit>& hits);
    void addMatches(const std::vector<SearchHit>& hits);
    void showMatch(int index);

    bool hasSelection() const { return m_selection.has_value(); }
    void copySelection();
    QString selectedText(bool* complete) const; // まだ読み込んでいないページがあれば、complete が false
    void clearSelection();
    std::map<int, std::vector<fz_rect>> selectionAreas() const; // 選んでいる文字の範囲。行ごとに 1 つ
    void selectPageText();
    // 選んだ文字に線や色を付ける。選んでいなければ、道具を切り替える
    void markSelection(Tool tool);
    // 見える範囲の小さな画像（描き終わるまでの代わり）
    void setThumbnail(int page, const QImage& image);
    QImage preview(int page) const; // 小さな画像。まだなければ空

    // 表示に必要なものがそろっているか（テスト用）
    bool isComplete() const;
    // ページの座標（pt）が、画面（viewport）のどこにあるか
    QPointF viewportPoint(int page, QPointF at) const;
    // 画面で delta（論理画素）だけ動かしたときの、ページの座標での動き
    QPointF pageDelta(int page, QPointF delta) const;
    // 画像を貼るときの、はじめの大きさ（pt）
    static QSizeF pictureSize(QSize pixels);
    // ファイルを紙面に落としたとき。at は viewport の座標。紙面の外か、画像でなければ false
    bool dropPicture(const QString& path, QPoint at);

signals:
    void pageChanged(int page);
    void zoomChanged();
    void handToolChanged(bool on);
    void historyChanged();
    void selectionChanged();
    void thumbnailsWanted(const std::vector<int>& pages);
    void linkActivated(const QString& uri);
    void pageMenuRequested(const QPoint& globalPosition);
    void inputStyled(const pagiseal::stamp::MarkSpec& spec); // 入力中に書式を変えた
    void repeatRequested();
    void replyRequested(int page, const pagiseal::pdf::MarkInfo& mark); // 選んだ注釈を、ほかのページにも置く

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool viewportEvent(QEvent* event) override;

private:
    struct Caret {
        int page = 0;
        int index = 0;
        auto operator<=>(const Caret&) const = default;
    };
    struct Selection {
        Caret anchor, head;
    };
    struct Position {
        int page;
        double x, y; // ページの座標（pt）
    };

    bool handKey(QObject* watched, QEvent* event); // 受け取ったら true
    void setHandHeld(bool held);
    void refreshCursor();

    QPoint origin() const; // 画面の左上にある、並び全体の座標
    QSize viewportPixels() const;
    double pixelScale() const { return m_scaleKey / 10000.0; }
    void relayout();
    void applyScale(double zoom, QPoint fixed); // fixed（画面の画素）の下にある場所を動かさない
    Position positionAt(QPoint viewportPixel) const;
    void scrollTo(const Position& position, QPoint viewportPixel);
    void updateScrollBars();
    void viewChanged();
    void requestVisible();
    std::vector<TileKey> tilesIn(const QRect& area) const;
    void drawPage(QPainter& painter, int page, const QRect& visible);
    void fillQuads(QPainter& painter, int page, const std::vector<fz_quad>& quads, const QColor& color);

    std::optional<Caret> caretAt(QPoint viewportPixel, bool nearest) const;
    const pdf::Link* linkAt(QPoint viewportPixel) const;
    void remember();
    QPoint toPixels(QPointF logical) const;

    QPointF pointOn(int page, QPoint viewportPixel) const;
    bool needsTile(const TileKey& key) const { return !m_tiles.contains(key) || m_staleTiles.contains(key); }
    bool needsText(int page) const { return !m_text.contains(page) || m_staleText.contains(page); }
    void startInput(int page, const stamp::MarkSpec& spec, int id);
    void placeInput();
    void showInputStyle();
    void changeInputStyle(const std::function<void(stamp::MarkStyle&)>& change);
    void focusMoved(QWidget* now);
    bool textNear(int page, QPointF at) const;
    void pasteMark(int page, QPointF at);
    std::vector<pdf::TextChar> selectedChars(int page) const;

    QPointer<DocumentWorker> m_worker;
    MarkLayer* m_marks;
    EditLayer* m_edit;
    std::shared_ptr<const DocumentInfo> m_info;
    PageLayout m_layout;
    LayoutOptions m_options;
    double m_zoom = 1;
    int m_scaleKey = 10000;
    Fit m_fit = Fit::Width;
    int m_page = 0;

    QCache<TileKey, QImage> m_tiles;
    QCache<int, QImage> m_thumbnails;
    QHash<int, std::shared_ptr<const PageText>> m_text;
    // 変更の前の内容。新しいものが届くまで、そのまま見せる
    QSet<TileKey> m_staleTiles;
    QSet<int> m_staleText, m_staleThumbnails;
    QTimer m_requestTimer;

    QHash<int, std::vector<int>> m_matchesOnPage;
    std::vector<SearchHit> m_matches;
    int m_currentMatch = -1;

    std::optional<Selection> m_selection;
    bool m_selecting = false;
    bool m_panning = false;
    Qt::MouseButton m_panButton = Qt::NoButton;
    bool m_handHeld = false, m_handTool = false;
    bool m_copyWhenReady = false;
    int m_dragPage = 0;
    QPoint m_pressed;
    QPoint m_lastMouse;
    QTimer m_autoScroll;

    std::vector<Position> m_back, m_forward;

    struct Input {
        InputEdit* editor = nullptr;
        int page = 0;
        int id = 0;
        stamp::MarkSpec spec;
        QPointF corner;   // 文字の始まりの角。横書きは左上、縦書きは右上（ページの座標）
        double wrap = 0;  // 折り返す長さ（pt）。0 なら紙の端まで
        bool styled = false;
    };
    std::optional<Input> m_input;
    QFontComboBox* m_inputFont;
    TextFormatBar* m_format; // 入力している間だけ出す
    bool m_styling = false;
};

} // namespace pagiseal::app
