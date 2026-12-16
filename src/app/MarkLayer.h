#pragma once

#include "app/DocumentWorker.h"
#include "core/stamp/MarkSpec.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>

#include <deque>
#include <optional>

class QPainter;

namespace pagiseal::app {

enum class Tool { Select, Text, Highlight, Underline, StrikeOut, Note, Ink, Line, Arrow, Rectangle, Ellipse, Callout, Polygon, PolyLine, Distance, Area, Sign, Picture, Stamp };

// 紙面の上で、注釈を置く・選ぶ・動かす操作を受け持つ。
// 座標はページの左上が原点（pt）。画面の画素との変換は PageView が行う
class MarkLayer : public QObject {
    Q_OBJECT
public:
    explicit MarkLayer(QObject* parent) : QObject(parent) {}

    void setWorker(DocumentWorker* worker);
    void setAuthor(const QString& author) { m_author = author; }
    void setPageSizes(std::function<QSizeF(int)> sizes) { m_pageSize = std::move(sizes); }

    Tool tool() const { return m_tool; }
    void setTool(Tool tool);
    void startBand(int page, QPointF at); // 文字のないところから、蛍光ペンなどを引き始める
    bool marksText() const { return m_tool == Tool::Highlight || m_tool == Tool::Underline || m_tool == Tool::StrikeOut; }
    // 長さと面積を測るときの、1 pt あたりの長さと単位
    void setMeasure(double perPoint, const QString& unit) { m_perPoint = perPoint; m_unit = unit; }
    bool isDrawingPath() const { return m_path; }
    void finishPath(); // 多角形・折れ線を描き終える
    // 押す印鑑。押すたびに nextValues で日時や連番を決める
    void setStamp(const stamp::StampTemplate& stamp, std::function<stamp::StampValues()> nextValues, bool keep);
    // チェックなどの印。fit なら、クリックした場所の枠に大きさを合わせる
    void setSign(stamp::Sign sign, bool fit);
    stamp::Sign sign() const { return m_sign; }
    // 選んでいる印の形を変える
    void changeSign(stamp::Sign sign);
    // 次にクリックした場所に貼る画像。size は置くときの大きさ（pt）
    void setPicture(const QByteArray& file, QSizeF size);
    void placePicture(int page, QPointF at, const QByteArray& file, QSizeF size);
    const stamp::MarkStyle& style() const { return m_style; }
    // 選んでいる注釈があれば、それにも反映する
    void setStyle(const stamp::MarkStyle& style);

    struct Selected {
        int page = 0;
        pdf::MarkInfo info;
        std::optional<stamp::MarkSpec> spec; // PagiSeal で作ったものだけ
    };
    const std::optional<Selected>& selected() const { return m_selected; }
    void select(int page, const pdf::MarkInfo& info);
    void clearSelection();
    void deleteSelected();
    void nudge(double dx, double dy);
    void rotateSelected(double degrees);
    // 選んでいる注釈を、ほかのページの同じ位置にも置く
    void repeatSelected(const std::vector<int>& pages);
    void replace(int page, int id, const stamp::MarkSpec& spec) { apply(page, id, spec); }
    void remove(int page, int id);
    void replaceText(int page, int id, const QString& text);
    QByteArray copySelected() const;
    void paste(const QByteArray& json, int page, QPointF at);

    void add(int page, const stamp::MarkSpec& spec, bool selectAfter);
    void markText(int page, const std::vector<pdf::TextChar>& chars);
    void addSeam(const stamp::StampTemplate& stamp, const stamp::StampValues& values, const std::vector<int>& pages,
                 const std::vector<pdf::PageSize>& sizes, double fromTop);

    // scale は 1 pt あたりの画素数、turn は表示の回転（度）
    bool press(int page, QPointF at, double scale, int turn);
    void drag(QPointF at, Qt::KeyboardModifiers modifiers);
    void release(QSizeF pageSize);
    bool isDragging() const { return m_drag != Drag::None; }
    void hover(int page, QPointF at, int turn);
    void leave();
    bool cancel(); // Esc。やめるものがなければ false
    std::optional<Qt::CursorShape> cursorAt(int page, QPointF at, double scale) const;

    void marksLoaded(int page, const std::vector<pdf::MarkInfo>& marks);
    const std::vector<pdf::MarkInfo>& marksOn(int page) const;
    void forgetPages(); // ページの並びが変わった
    void pageRedrawn();  // 変更を反映した紙面が描き終わった
    const pdf::MarkInfo* markAt(int page, QPointF at, double tolerance) const;

    void paint(QPainter& painter, int page, double scale) const; // painter はページの座標

signals:
    void changed();
    void toolChanged();
    void selectionChanged();
    void stamped(const QString& stampId); // 印鑑を 1 回押した
    void textRequested(int page, const pagiseal::stamp::MarkSpec& spec, int id); // id が 0 なら新しく置く

private:
    enum class Drag { None, Move, Resize, Rotate, Create, Tip };
    bool startPath(int page, QPointF at, double scale);
    struct Box {
        QPointF center;
        QSizeF size;
        double angle = 0;
        QPointF corner(int index) const;
        QPointF rotateHandle(double scale) const;
    };
    Box selectedBox() const;
    void commit();
    void apply(int page, int id, const stamp::MarkSpec& spec);
    void pressSign(int page, QPointF at, int turn);
    void placeSign(const QRectF& box);
    stamp::MarkSpec signAt(QPointF at, int turn) const;
    const std::optional<stamp::MarkSpec>& specOf(int page, const pdf::MarkInfo& mark) const;
    stamp::MarkSpec stampAt(QPointF at, int turn, const stamp::StampValues& values) const;

    QPointer<DocumentWorker> m_worker;
    QHash<int, std::vector<pdf::MarkInfo>> m_marks;
    mutable QHash<std::pair<int, int>, std::optional<stamp::MarkSpec>> m_specs; // 読み取った内容の控え（ページ, id）
    QString m_author;
    std::function<QSizeF(int)> m_pageSize; // ページの大きさ（pt）
    Tool m_tool = Tool::Select;
    stamp::MarkStyle m_style;
    std::optional<stamp::StampTemplate> m_stamp;
    std::function<stamp::StampValues()> m_nextValues;
    bool m_keep = false;
    QSizeF m_pictureSize;
    stamp::Sign m_sign = stamp::Sign::Check;
    bool m_fitSign = true;
    std::deque<std::pair<int, stamp::MarkSpec>> m_signs; // 枠を調べ終わるのを待っている印
    std::pair<int, QPointF> m_lastSign{-1, {}};
    QElapsedTimer m_signClock;

    std::optional<Selected> m_selected;
    std::pair<int, int> m_selectWhenReady{-1, 0}; // 置いたばかりの注釈
    bool m_selectAdded = false;

    double m_perPoint = 25.4 / 72;
    QString m_unit = QStringLiteral("mm");
    bool m_path = false; // 多角形・折れ線を描いている途中

    Drag m_drag = Drag::None;
    int m_dragPage = 0;
    int m_dragTurn = 0;
    int m_corner = 0;
    bool m_moved = false;
    QPointF m_start, m_last;
    Box m_startBox;
    std::optional<stamp::MarkSpec> m_startSpec;

    // 紙面に反映されるまでの間、重ねて見せるもの
    std::optional<std::pair<int, stamp::MarkSpec>> m_ghost;
    bool m_ghostCommitted = false;
    std::optional<std::pair<int, stamp::MarkSpec>> m_hover;
};

} // namespace pagiseal::app
