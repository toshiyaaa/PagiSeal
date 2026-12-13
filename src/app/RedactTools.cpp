#include "app/RedactTools.h"

#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/PageRange.h"
#include "app/PageView.h"
#include "core/pdf/Redact.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QVBoxLayout>

namespace pagiseal::app {

namespace {
class RedactTools {
    Q_DECLARE_TR_FUNCTIONS(RedactTools)
};
} // namespace

void redactAreas(const ToolContext& tools)
{
    DocumentWorker* worker = tools.tab->worker();
    tools.tab->view()->editing()->askArea(
        [worker](int page, const QRectF& area) {
            if (area.width() > 2 && area.height() > 2)
                worker->edit([page, r = fz_rect{float(area.left()), float(area.top()), float(area.right()), float(area.bottom())}](pdf::Document& d) {
                    pdf::markForRedaction(d, page, {r});
                });
        },
        true);
}

void redactSelection(const ToolContext& tools)
{
    const auto ranges = tools.tab->view()->selectionAreas();
    if (ranges.empty()) {
        showInfo(tools.window, RedactTools::tr("黒く塗りつぶして消す"), RedactTools::tr("先に、消したい文字をマウスでなぞって選んでください"));
        return;
    }
    tools.tab->worker()->edit([ranges](pdf::Document& d) {
        d.operation("墨消しの印", [&] {
            for (const auto& [page, areas] : ranges)
                pdf::markForRedaction(d, page, areas);
        });
    });
    tools.tab->view()->clearSelection();
}

void redactPages(const ToolContext& tools)
{
    const int count = tools.tab->view()->pageCount();
    const std::vector<int> pages = askPages(tools.window, RedactTools::tr("黒く塗りつぶして消す"), RedactTools::tr("ページ全体に印を付けるページ："),
                                            QString::number(tools.tab->view()->currentPage() + 1), count);
    if (pages.empty())
        return;
    tools.tab->worker()->edit([pages](pdf::Document& d) {
        d.operation("墨消しの印", [&] {
            const auto sizes = d.pageSizes();
            for (const int page : pages)
                pdf::markForRedaction(d, page, {{0, 0, sizes[size_t(page)].width, sizes[size_t(page)].height}});
        });
    });
}

void applyRedaction(const ToolContext& tools)
{
    int count = 0;
    tools.tab->perform([&](pdf::Document& d) { count = pdf::countRedactions(d); });
    const QString title = RedactTools::tr("印を付けた場所を消す");
    if (count == 0) {
        showInfo(tools.window, title, RedactTools::tr("塗りつぶす場所の印がありません。先に、消したい範囲や文字に印を付けてください"));
        return;
    }
    ToolDialog dialog(tools.window, title, RedactTools::tr("消す"));
    dialog.addNote(RedactTools::tr("印を付けた %1 か所の文字・画像・線を、データごと消して黒く塗ります。"
                                   "\n重なっている書き込みと入力欄も消えます。\n\n保存すると、消したものは元に戻せません。元のファイルを残すには、［名前を付けて保存］を使ってください。").arg(count));
    auto* art = new QCheckBox(RedactTools::tr("少しでも触れている線や図形は、丸ごと消す"));
    dialog.body()->addWidget(art);
    auto* hidden = new QCheckBox(RedactTools::tr("続けて、隠れた情報（作成者・添付・見えない文字など）も調べる"));
    hidden->setChecked(true);
    dialog.body()->addWidget(hidden);
    if (!dialog.run())
        return;
    pdf::RedactionOptions options;
    options.removeTouchedArt = art->isChecked();
    tools.tab->worker()->edit([options](pdf::Document& d) { pdf::applyRedactions(d, options); });
    if (hidden->isChecked())
        cleanHidden(tools);
}

void cleanHidden(const ToolContext& tools)
{
    const QString title = RedactTools::tr("隠れた情報の削除");
    pdf::HiddenInfo info;
    if (!tools.tab->perform([&](pdf::Document& d) { info = pdf::findHidden(d); }).isEmpty())
        return;
    ToolDialog dialog(tools.window, title, RedactTools::tr("選んだものを消す"));
    struct Item {
        bool found;
        QString text;
        bool pdf::CleanOptions::*option;
        bool on;
        QCheckBox* box = nullptr;
    };
    Item items[] = {
        {info.properties, RedactTools::tr("文書の情報（題名・作成者・使ったソフト・日時）"), &pdf::CleanOptions::properties, true},
        {info.marks > 0, RedactTools::tr("書き込み・ふせん・印鑑（%1 個）").arg(info.marks), &pdf::CleanOptions::marks, false},
        {info.attachments > 0, RedactTools::tr("添付ファイル（%1 個）").arg(info.attachments), &pdf::CleanOptions::attachments, true},
        {info.scripts, RedactTools::tr("自動で動くプログラム（スクリプト）"), &pdf::CleanOptions::scripts, true},
        {info.hiddenTextPages > 0, RedactTools::tr("見えない文字（%1 ページ。文字認識の結果も消えます）").arg(info.hiddenTextPages), &pdf::CleanOptions::hiddenText, false},
        {info.outline, RedactTools::tr("しおり"), &pdf::CleanOptions::outline, false}};
    bool any = false;
    for (Item& i : items)
        if (i.found) {
            i.box = new QCheckBox(i.text);
            i.box->setChecked(i.on);
            dialog.body()->addWidget(i.box);
            any = true;
        }
    if (info.hiddenLayers)
        dialog.addNote(RedactTools::tr("非表示のレイヤーがあります。中身は、ここでは消せません。確実に消すには、ページを画像に変換してから PDF にしてください。"));
    if (!any) {
        showInfo(tools.window, title, info.hiddenLayers ? RedactTools::tr("非表示のレイヤーがあります。中身は、ここでは消せません。確実に消すには、ページを画像に変換してから PDF にしてください。")
                                                        : RedactTools::tr("隠れた情報は見つかりませんでした"));
        return;
    }
    if (!dialog.run())
        return;
    pdf::CleanOptions options;
    for (const Item& i : items)
        if (i.box)
            options.*i.option = i.box->isChecked();
    tools.tab->worker()->edit([options](pdf::Document& d) { pdf::removeHidden(d, options); });
}

} // namespace pagiseal::app
