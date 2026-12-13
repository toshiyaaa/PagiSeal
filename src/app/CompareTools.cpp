#include "app/CompareTools.h"

#include "app/CombineDialog.h"
#include "app/DocumentTab.h"
#include "app/StampLibrary.h"
#include "app/Theme.h"
#include "core/pdf/Compare.h"
#include "core/stamp/MarkSpec.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTemporaryDir>
#include <QVBoxLayout>

namespace pagiseal::app {

using pdf::Change;
using pdf::ChangeKind;

namespace {

class CompareTools {
    Q_DECLARE_TR_FUNCTIONS(CompareTools)
};

QRectF rectOf(const fz_rect& r) { return {r.x0, r.y0, double(r.x1 - r.x0), double(r.y1 - r.y0)}; }

// 1 ページを、違いの場所に色を付けて見せる
class Sheet : public QScrollArea {
public:
    explicit Sheet(const QString& title)
    {
        m_label = new QLabel;
        m_label->setAlignment(Qt::AlignCenter);
        setWidget(m_label);
        setWidgetResizable(true);
        setAccessibleName(title);
        setMinimumWidth(260);
    }
    void show(const pdf::Document& document, int page, const std::vector<std::pair<QRectF, QColor>>& marks, const QRectF& focus)
    {
        if (page < 0) {
            m_label->setPixmap({});
            m_label->setText(CompareTools::tr("このページはありません"));
            return;
        }
        const pdf::PageSize size = document.pageSizes()[size_t(page)];
        const double ratio = devicePixelRatioF(), k = std::max(0.3, (viewport()->width() - 12) / double(size.width)) * ratio;
        const pdf::Image image = document.render(page, float(72 * k));
        QImage picture = QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).convertToFormat(QImage::Format_RGB32);
        QPainter p(&picture);
        p.scale(k, k);
        for (const auto& [area, color] : marks) {
            p.setCompositionMode(QPainter::CompositionMode_Multiply);
            p.fillRect(area.adjusted(-1, -1, 1, 1), color);
        }
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        if (!focus.isEmpty()) {
            p.setPen(QPen(theme::light().seal, 2));
            p.drawRect(focus.adjusted(-3, -3, 3, 3));
        }
        p.end();
        picture.setDevicePixelRatio(ratio);
        m_label->setPixmap(QPixmap::fromImage(picture));
        verticalScrollBar()->setRange(0, std::max(0, int(picture.height() / ratio) - viewport()->height()));
        verticalScrollBar()->setValue(int(focus.center().y() * k / ratio) - viewport()->height() / 2);
    }

private:
    QLabel* m_label;
};

QString describe(const Change& c)
{
    const auto shorten = [](const std::string& s) {
        QString t = QString::fromStdString(s).simplified();
        return t.size() > 60 ? t.left(60) + u'…' : t;
    };
    const int page = (c.newPage >= 0 ? c.newPage : c.oldPage) + 1;
    switch (c.kind) {
    case ChangeKind::Added: return c.newText.empty() ? CompareTools::tr("%1 ページ：ページが増えた").arg(page) : CompareTools::tr("%1 ページ：追加「%2」").arg(page).arg(shorten(c.newText));
    case ChangeKind::Removed: return c.oldText.empty() ? CompareTools::tr("前の %1 ページ：ページがなくなった").arg(page) : CompareTools::tr("%1 ページ：削除「%2」").arg(page).arg(shorten(c.oldText));
    case ChangeKind::Replaced: return CompareTools::tr("%1 ページ：変更「%2」→「%3」").arg(page).arg(shorten(c.oldText), shorten(c.newText));
    case ChangeKind::Look: break;
    }
    return CompareTools::tr("%1 ページ：見た目の違い（画像・図・書き込みなど）").arg(page);
}

const QColor kRemoved(0xFF, 0xC2, 0xC2), kAdded(0xB9, 0xF0, 0xB9), kLook(0xC9, 0xD8, 0xFF);

} // namespace

void compareFiles(const ToolContext& tools, const QString& before, const QString& after, const QString& beforeName, const QString& afterName,
                  const QString& beforePassword, const QString& afterPassword)
{
    const QString title = CompareTools::tr("2 つの PDF の比較");
    std::vector<Change> changes;
    if (!runInBackground(tools.window, tools.context, title, CompareTools::tr("違いを調べています…"), 100, [&](pdf::Context& context, TaskProgress& progress) {
            pdf::Document a(context, toPath(before), beforePassword.toStdString()), b(context, toPath(after), afterPassword.toStdString());
            changes = pdf::compareDocuments(a, b, [&](int percent) { return progress.step(percent); });
        }))
        return;
    if (changes.empty()) {
        showInfo(tools.window, title, CompareTools::tr("文字にも見た目にも、違いは見つかりませんでした"));
        return;
    }
    const std::unique_ptr<pdf::Context> context = tools.context.clone();
    pdf::Document a(*context, toPath(before), beforePassword.toStdString()), b(*context, toPath(after), afterPassword.toStdString());

    ToolDialog dialog(tools.window, title, {});
    dialog.setWindowFlag(Qt::WindowMaximizeButtonHint);
    dialog.resize(1180, 760);
    auto* split = new QSplitter;
    auto* list = new QListWidget;
    list->setObjectName("hits");
    list->setWordWrap(true);
    list->setMinimumWidth(220);
    list->setAccessibleName(CompareTools::tr("違いの一覧"));
    for (const Change& c : changes)
        list->addItem(describe(c));
    split->addWidget(list);
    const auto column = [&](const QString& heading, const QString& name) {
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout(box);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* label = new QLabel(QStringLiteral("%1：%2").arg(heading, name));
        label->setToolTip(name);
        layout->addWidget(label);
        auto* sheet = new Sheet(heading);
        layout->addWidget(sheet, 1);
        split->addWidget(box);
        return sheet;
    };
    Sheet* left = column(CompareTools::tr("前"), beforeName);
    Sheet* right = column(CompareTools::tr("後"), afterName);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    split->setStretchFactor(2, 2);
    dialog.body()->addWidget(new QLabel(CompareTools::tr("%1 か所の違いがあります（赤：なくなった、緑：増えた、青：見た目の違い）").arg(changes.size())));
    dialog.body()->addWidget(split, 1);
    const auto show = [&](int row) {
        if (row < 0)
            return;
        const Change& now = changes[size_t(row)];
        std::vector<std::pair<QRectF, QColor>> oldMarks, newMarks;
        QRectF oldFocus, newFocus;
        for (const Change& c : changes) {
            if (c.oldPage == now.oldPage)
                for (const fz_rect& r : c.oldAreas)
                    oldMarks.emplace_back(rectOf(r), c.kind == ChangeKind::Look ? kLook : kRemoved);
            if (c.newPage == now.newPage)
                for (const fz_rect& r : c.newAreas)
                    newMarks.emplace_back(rectOf(r), c.kind == ChangeKind::Look ? kLook : kAdded);
        }
        for (const fz_rect& r : now.oldAreas)
            oldFocus = oldFocus.united(rectOf(r));
        for (const fz_rect& r : now.newAreas)
            newFocus = newFocus.united(rectOf(r));
        left->show(a, now.oldPage, oldMarks, oldFocus);
        right->show(b, now.newPage, newMarks, newFocus);
    };
    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, show);
    QObject::connect(split, &QSplitter::splitterMoved, &dialog, [&] { show(list->currentRow()); });
    auto* save = dialog.buttons()->addButton(CompareTools::tr("違いに印を付けた PDF を保存…"), QDialogButtonBox::ActionRole);
    QObject::connect(save, &QPushButton::clicked, &dialog, [&] {
        const QFileInfo info(tools.tab->path());
        QString path = QFileDialog::getSaveFileName(&dialog, title, info.absolutePath() + '/' + info.completeBaseName() + CompareTools::tr("_違い") + ".pdf", CompareTools::tr("PDF ファイル (*.pdf)"));
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += ".pdf";
        if (QFileInfo(path) == info) {
            showInfo(&dialog, title, CompareTools::tr("開いているファイルとは違う名前にしてください"));
            return;
        }
        try {
            pdf::Document marked(*context, toPath(after), afterPassword.toStdString());
            for (const Change& c : changes) {
                if (c.newPage < 0 || c.newAreas.empty())
                    continue;
                stamp::MarkSpec spec;
                spec.type = pdf::MarkType::Highlight;
                spec.style.color = c.kind == ChangeKind::Look ? kLook : kAdded;
                spec.author = StampLibrary::profile().name;
                spec.text = describe(c);
                for (const fz_rect& r : c.newAreas)
                    spec.quads.push_back(QPolygonF({rectOf(r).topLeft(), rectOf(r).topRight(), rectOf(r).bottomRight(), rectOf(r).bottomLeft()}));
                pdf::addMark(marked, c.newPage, spec.build());
            }
            marked.writeCopy(toPath(path));
            tools.open(path);
        } catch (const std::exception& e) {
            QMessageBox::warning(&dialog, title, QString::fromUtf8(e.what()));
        }
    });
    QMetaObject::invokeMethod(&dialog, [&] { list->setCurrentRow(0); }, Qt::QueuedConnection); // 大きさが決まってから描く
    dialog.exec();
}

void comparePdf(const ToolContext& tools)
{
    const QString title = CompareTools::tr("2 つの PDF の比較");
    ToolDialog dialog(tools.window, title, CompareTools::tr("PDF を選んで比べる"));
    dialog.rows()->addRow(CompareTools::tr("今の PDF"), new QLabel(QFileInfo(tools.tab->path()).fileName()));
    auto* order = new QComboBox;
    order->addItems({CompareTools::tr("今の PDF が新しい"), CompareTools::tr("今の PDF が古い")});
    dialog.rows()->addRow(CompareTools::tr("どちらが新しいか"), order);
    if (!dialog.run())
        return;
    const QString other = QFileDialog::getOpenFileName(tools.window, CompareTools::tr("比べる PDF"), QFileInfo(tools.tab->path()).absolutePath(), CompareTools::tr("PDF ファイル (*.pdf)"));
    if (other.isEmpty())
        return;
    QString password;
    int pages = 0;
    if (!askPassword(tools.window, tools.context, other, &password, &pages))
        return;
    QTemporaryDir folder;
    const QString copy = folder.filePath("current.pdf");
    if (const QString error = tools.tab->writeCopy(copy); !error.isEmpty()) {
        QMessageBox::warning(tools.window, title, error);
        return;
    }
    const QString mine = QFileInfo(tools.tab->path()).fileName(), theirs = QFileInfo(other).fileName();
    if (order->currentIndex() == 0)
        compareFiles(tools, other, copy, theirs, mine, password, tools.tab->password());
    else
        compareFiles(tools, copy, other, mine, theirs, tools.tab->password(), password);
}

} // namespace pagiseal::app
