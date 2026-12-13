#pragma once

#include "app/ToolDialog.h"
#include "core/pdf/Document.h"

#include <QRectF>
#include <QString>

#include <atomic>
#include <functional>

class QPainter;
class QPrinter;

namespace pagiseal::app {

enum class PrintSize { Fit, Actual }; // 用紙に収める、実際の大きさ
enum class PrintMarks { All, NoNotes, None };

struct PrintSetup {
    enum class Layout { Single, Many, Booklet, Poster };
    std::vector<int> pages{}; // 0 から
    PrintSize size = PrintSize::Fit;
    Layout layout = Layout::Single;
    int perSheet = 2;        // Many：2・4・6・8・9・16
    bool frame = false;      // Many：ページの枠を描く
    bool rightToLeft = false; // Many・Booklet：右から並べる、右とじ
    int columns = 2, rows = 2; // Poster：1 ページを何枚の紙に分けるか
    double overlap = 10;       // Poster：のりしろ（mm）
};

// 紙 1 枚（片面）に置くもの
struct PrintItem {
    int page = 0;
    QRectF cell{0, 0, 1, 1}; // 紙の中の場所（0〜1）
    int column = 0, row = 0; // Poster の何枚目か
};
using PrintSheet = std::vector<PrintItem>;

std::vector<PrintSheet> planSheets(const PrintSetup& setup);
// 紙を横向きに使うか。Single では、ページごとに回して入れるので使わない
bool wantsLandscape(const PrintSetup& setup, const pdf::PageSize& firstPage);
// paper は、印刷できる範囲（画素）。見本にも使う
void drawSheet(QPainter& painter, const pdf::Document& document, const PrintSetup& setup, const PrintSheet& sheet, const QRectF& paper, double dpi,
               const std::atomic<bool>& cancelled);

// 進み具合は、印刷した紙の枚数で知らせる。中止・失敗のときは false か例外
bool printPages(QPrinter& printer, const pdf::Document& document, const PrintSetup& setup, const std::atomic<bool>& cancelled,
                const std::function<void(int)>& progress);

// 印刷の設定とプリンターの画面を出し、裏で印刷する
void printDocument(const ToolContext& tools);

} // namespace pagiseal::app
