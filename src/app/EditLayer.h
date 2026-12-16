#pragma once

#include "app/DocumentWorker.h"

#include <QFont>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <optional>

class QKeyEvent;
class QMenu;
class QPainter;
class QPlainTextEdit;

namespace pagiseal::app {

class InputEdit;
class PageView;
class TextFormatBar;

enum class EditMode { View, Content, Form };

// 本文に書く文字の設定
struct ContentStyle {
    pdf::FontFile font;
    double size = 12;
    QColor color{0x11, 0x11, 0x11};
    QFont screen{}; // 入力している間の見た目
    bool vertical = false;
};

// 選んでいる行の書式の変更。指定したものだけ変わる
struct LineStyle {
    pdf::FontFile font{};
    QFont screen{}; // font を画面で使うときの指定
    double size = 0;
    std::optional<QColor> color{};
    std::optional<double> spacing{}; // 字間（pt）
    double pitch = 0;              // 行間（文字の大きさの何倍か）
    pdf::TextEditOptions::Align align = pdf::TextEditOptions::Align::Keep;
};

// 紙面の上で、本文・画像の編集、入力欄への記入と作成、範囲の指定を受け持つ。
// 座標はページの左上が原点（pt）
class EditLayer : public QObject {
    Q_OBJECT
public:
    explicit EditLayer(PageView* view);

    void setWorker(DocumentWorker* worker);
    EditMode mode() const { return m_mode; }
    void setMode(EditMode mode);

    // 紙面の上を囲んでもらう。クリックだけなら、大きさが 0 の範囲になる。
    // repeat なら、Esc で終わるまで続ける
    using AreaCallback = std::function<void(int page, const QRectF& area)>;
    void askArea(AreaCallback done, bool repeat = false);
    bool askingArea() const { return m_area.has_value(); }

    void setParagraphMode(bool on) { m_paragraph = on; } // 行ではなく、段落ごとに直す
    bool paragraphMode() const { return m_paragraph; }
    void startAddingText(const ContentStyle& style); // 次にクリックした場所に書く
    void restyle(const LineStyle& style); // 新しい文字を入力しているときは、その文字を変える
    bool placingText() const { return m_placing.has_value(); } // 書く場所のクリックを待っている
    bool addingText() const { return m_input && m_input->kind == Kind::None; }
    void setVerticalText(bool on); // 入力している文字か、選んでいる行の向きを変える
    // panel と bar を操作している間は、入力を終わらせない。bar は、入力している間だけ入力欄のそばに出す
    void setStyleTools(QWidget* panel, TextFormatBar* bar);
    bool isTyping() const { return m_input.has_value(); }
    bool typingField() const { return m_input && m_input->kind == Kind::Field; }
    double typingSize() const { return m_input ? m_input->fontSize : 0; }
    bool typingVertical() const { return m_input && m_input->style.vertical; }
    void moveInput(QPoint delta); // 入力している文字の位置を動かす（画面の論理画素）
    double selectedPitch() const; // 選んでいる段落の行間。1 行だけなら 0
    const pdf::TextLine* selectedLine() const;
    const pdf::PageImage* selectedImage() const;
    int selectedPage() const { return m_page; }
    void changeImage(const pdf::ImageChange& change);

    const pdf::Field* selectedField() const;
    const std::vector<pdf::Field>& fieldsOn(int page) const;

    bool press(int page, QPointF at, double scale);
    void drag(QPointF at, Qt::KeyboardModifiers modifiers);
    void release();
    bool isDragging() const { return m_drag != Drag::None; }
    bool doubleClick(int page, QPointF at);
    bool keyPress(QKeyEvent* event);
    bool cancel();
    void hover(int page, QPointF at);
    std::optional<Qt::CursorShape> cursorAt(int page, QPointF at, double scale) const;
    QString toolTipAt(int page, QPointF at) const;
    bool fillMenu(QMenu& menu, int page, QPointF at);

    void pageLoaded(int page, const PageText& text);
    void forgetPages();
    void paint(QPainter& painter, int page, double scale) const;

    void finishInput();
    void placeInput();
    QPlainTextEdit* input() const;

signals:
    void changed();
    void modeChanged();
    void selectionChanged();
    void typingChanged(); // 入力を始めた・終わった
    void signatureChosen(int page, const pagiseal::pdf::Field& field);
    void fieldEditRequested(int page, const pagiseal::pdf::Field& field); // 欄の設定を開く
    void imageReplaceRequested();
    void imageExportRequested();
    void imageCopyRequested();
    void linkEditRequested(int page, const pagiseal::pdf::Link& link);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void makeRoom();
    void fillContentMenu(QMenu& menu, int page, QPointF at);
    enum class Drag { None, Area, Move, Resize };
    enum class Kind { None, Line, Image, Field };
    struct Input {
        InputEdit* editor = nullptr;
        int page = 0;
        QRectF area;
        Kind kind = Kind::None; // None なら、新しい文字
        int index = 0;          // 行の番号か、欄の id
        bool paragraph = false;
        bool multiline = false;
        double fontSize = 12;
        QString before;
        QString composing; // 日本語入力で、まだ確定していない文字
        ContentStyle style;
        QPointF corner;            // 最初の文字の左上
        double pitch = 1.6;        // 縦書きの列の間隔（文字の大きさの何倍か）
        bool wasVertical = false;
        bool moved = false, styled = false;
        LineStyle change;          // 入力中に変えた書式
    };
    Input inputFor(int page, int index) const; // 行か段落を直す準備
    void rewriteLine(const Input& input, const QString& text);
    void focusMoved(QWidget* now);
    const pdf::Field* fieldAt(int page, QPointF at) const;
    int lineAt(int page, QPointF at) const;
    int imageAt(int page, QPointF at) const;
    const pdf::Link* linkAt(int page, QPointF at) const;
    QRectF selectedArea() const;
    void select(Kind kind, int page, int index);
    void startField(int page, const pdf::Field& field);
    void startLine(int page, int index, std::optional<QPointF> at = {}); // at を渡すと、そこにカーソルを置く
    void startInput(Input input, const QString& text);
    void commitLine(const Input& input, const QString& text);
    void stepField(int page, int id, int direction);
    QRectF paragraphArea(int page, int index, QString* text) const;

    PageView* m_view;
    QPointer<DocumentWorker> m_worker;
    EditMode m_mode = EditMode::View;
    QHash<int, PageText> m_pages;

    struct Area {
        AreaCallback done;
        bool repeat = false;
    };
    std::optional<Area> m_area;
    std::optional<ContentStyle> m_placing; // 文字を置く場所を待っている
    bool m_paragraph = false;

    Kind m_kind = Kind::None;
    int m_page = 0;
    int m_index = 0;
    std::pair<int, int> m_hover{-1, -1};

    Drag m_drag = Drag::None;
    int m_dragPage = 0;
    int m_corner = 0;
    QPointF m_start;
    QRectF m_startArea, m_dragArea;

    std::optional<Input> m_input;
    QPointer<QWidget> m_panel;
    QPointer<TextFormatBar> m_bar;
};

// 同梱のフォントのうち、元の書体に近いもの
std::filesystem::path similarFont(bool serif, bool bold);

} // namespace pagiseal::app
