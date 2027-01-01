#include "app/DocumentTab.h"

#include "app/MarkLayer.h"
#include "app/CombineDialog.h"
#include "app/MarkPanel.h"
#include "app/StampLibrary.h"
#include "app/ToolDialog.h"
#include "app/OutlinePanel.h"
#include "app/PageView.h"
#include "app/Recovery.h"
#include "app/SearchPanel.h"
#include "app/Theme.h"
#include "app/ThumbnailPanel.h"
#include "core/pdf/Pages.h"

#include <QPlainTextEdit>
#include <QMessageBox>
#include <QFileDialog>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace pagiseal::app {

DocumentTab::DocumentTab(const pdf::Context& context, const QString& path, QWidget* parent)
    : QStackedWidget(parent), m_context(context), m_path(path)
{
    m_loading = new QLabel(tr("開いています…"));
    m_loading->setAlignment(Qt::AlignCenter);
    addWidget(m_loading);
    addWidget(buildPasswordPage());

    m_splitter = new QSplitter;
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(1);
    addWidget(m_splitter);

    m_sidebar = new QTabWidget;
    m_sidebar->setObjectName("sideTabs");
    m_sidebar->setDocumentMode(true);
    m_sidebar->setMinimumWidth(200);
    m_thumbnails = new ThumbnailPanel;
    m_outline = new OutlinePanel;
    m_search = new SearchPanel;
    m_sidebar->addTab(m_thumbnails, tr("ページ"));
    m_sidebar->addTab(m_outline, tr("しおり"));
    m_sidebar->addTab(m_search, tr("検索"));
    m_markList = new MarkPanel;
    m_sidebar->addTab(m_markList, tr("書き込み"));
    m_sidebar->setUsesScrollButtons(false); // タブが隠れない幅を、欄の最小の幅にする
    m_sidebar->setElideMode(Qt::ElideNone);
    m_view = new PageView;
    m_splitter->addWidget(m_sidebar);
    m_splitter->addWidget(m_view);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({theme::kSidebarWidth, 1000});

    m_worker = new DocumentWorker(context, path, this);
    connect(m_worker, &DocumentWorker::opened, this, &DocumentTab::showDocument);
    connect(m_worker, &DocumentWorker::openFailed, this, [this](bool passwordNeeded, const QString& detail) {
        if (!passwordNeeded) {
            emit failed(detail);
            return;
        }
        m_passwordError->setVisible(!m_worker->password().isEmpty());
        setCurrentIndex(1);
        m_password->setFocus();
        m_password->selectAll();
    });
    connect(m_worker, &DocumentWorker::thumbnailReady, this, [this](int page, const QImage& image) {
        m_view->setThumbnail(page, image);
        m_thumbnails->setThumbnail(page, image);
        std::erase(m_requested, page);
    });
    connect(m_worker, &DocumentWorker::searchResult, this, [this](int id, const std::vector<SearchHit>& hits) {
        if (id != m_searchId)
            return;
        m_view->addMatches(hits);
        m_search->addHits(hits);
    });
    connect(m_worker, &DocumentWorker::searchProgress, this, [this](int id, int done, int total) {
        if (id == m_searchId)
            m_search->setProgress(done, total);
    });

    connect(m_view, &PageView::thumbnailsWanted, this, [this](const std::vector<int>& pages) {
        m_viewThumbnails = pages;
        requestThumbnails();
    });
    connect(m_view, &PageView::pageChanged, m_thumbnails, &ThumbnailPanel::setCurrentPage);
    connect(m_thumbnails, &ThumbnailPanel::missingChanged, this, &DocumentTab::requestThumbnails);
    connect(m_thumbnails, &ThumbnailPanel::pageChosen, this, [this](int page) { m_view->goToPage(page); });
    connect(m_outline, &OutlinePanel::placeChosen, this, [this](int page, float y) { m_view->goToPage(page, y); });
    connect(m_outline, &OutlinePanel::linkChosen, m_view, &PageView::linkActivated);
    connect(m_outline, &OutlinePanel::outlineEdited, this, [this](const std::vector<pdf::OutlineItem>& items) {
        m_worker->edit([items](pdf::Document& d) { pdf::setOutline(d, items); });
    });
    connect(m_view, &PageView::pageChanged, m_outline, &OutlinePanel::setCurrentPlace);
    connect(m_search, &SearchPanel::searchRequested, this, [this](const QString& text) {
        m_view->setMatches({});
        m_searchId = m_worker->search(text, m_view->currentPage());
    });
    connect(m_search, &SearchPanel::hitChosen, m_view, &PageView::showMatch);

    connect(m_worker, &DocumentWorker::edited, this, &DocumentTab::documentEdited);
    connect(m_worker, &DocumentWorker::editFailed, this, &DocumentTab::editFailed);
    connect(m_worker, &DocumentWorker::textEdited, this, &DocumentTab::textEdited);
    connect(m_worker, &DocumentWorker::stateChanged, this, [this](const EditState& state) {
        m_state = state;
        if (isModified() && !m_backupTimer.isActive())
            m_backupTimer.start();
        emit stateChanged();
    });
    connect(m_worker, &DocumentWorker::copied, this, [this](const QString& path, const QString& error) {
        if (m_recovery && path == m_recovery->workFile() && error.isEmpty())
            m_recovery->commit();
    });
    connect(m_worker, &DocumentWorker::marksCollected, m_markList, &MarkPanel::setMarks);
    connect(m_markList, &MarkPanel::marksWanted, m_worker, &DocumentWorker::collectMarks);
    connect(m_markList, &MarkPanel::markChosen, this, [this](int page, const pdf::MarkInfo& mark) {
        m_view->marks()->setTool(Tool::Select);
        m_view->goToPage(page, std::max(0.1f, mark.area.y0 - 80));
        if (mark.replyTo == 0)
            m_view->marks()->select(page, mark);
    });
    connect(m_markList, &MarkPanel::replyRequested, this, &DocumentTab::writeReply);
    connect(m_view, &PageView::replyRequested, this, &DocumentTab::writeReply);
    connect(m_markList, &MarkPanel::deleteRequested, this, [this](const std::vector<std::pair<int, int>>& marks) {
        if (marks.empty() || (marks.size() > 1 && !confirm(this, tr("書き込みの削除"), tr("%1 個の書き込みを消しますか？（直後なら元に戻せます）").arg(marks.size()), tr("消す"))))
            return;
        m_view->marks()->clearSelection();
        m_worker->edit([marks](pdf::Document& d) {
            d.operation("書き込みの削除", [&] {
                for (const auto& [page, id] : marks) {
                    const auto now = pdf::listMarks(d, page); // 相手と一緒に消えた返信は飛ばす
                    if (std::any_of(now.begin(), now.end(), [id = id](const pdf::MarkInfo& m) { return m.id == id; }))
                        pdf::deleteMark(d, page, id);
                }
            });
        });
    });
    connect(m_markList, &MarkPanel::exportRequested, this, [this] {
        const QFileInfo info(m_path);
        QString path = QFileDialog::getSaveFileName(this, tr("書き込みだけを書き出す"), info.absolutePath() + '/' + info.completeBaseName() + tr("_書き込み") + ".pdf", tr("PDF ファイル (*.pdf)"));
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += ".pdf";
        const QString error = QFileInfo(path) == info ? tr("開いているファイルとは違う名前にしてください") : perform([path](pdf::Document& d) { pdf::exportMarks(d, toPath(path)); });
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("書き込みだけを書き出す"), error);
    });
    connect(m_markList, &MarkPanel::importRequested, this, [this] {
        const QString title = tr("ほかの PDF から書き込みを取り込む");
        const QString path = QFileDialog::getOpenFileName(this, title, QFileInfo(m_path).absolutePath(), tr("PDF ファイル (*.pdf)"));
        QString password;
        int pages = 0;
        if (path.isEmpty() || !askPassword(this, m_context, path, &password, &pages))
            return;
        auto count = std::make_shared<int>(-1);
        m_worker->edit([path, password, count](pdf::Document& d) {
            const pdf::Document source(d.context(), toPath(path), password.toStdString());
            *count = pdf::importMarks(d, source);
        });
        perform([](pdf::Document&) {});
        if (*count >= 0)
            showInfo(this, title, *count ? tr("%1 個の書き込みを取り込みました").arg(*count) : tr("新しく取り込む書き込みはありませんでした"));
    });

    // 変更してから 1 分後に控えを取る
    m_backupTimer.setSingleShot(true);
    m_backupTimer.setInterval(60'000);
    connect(&m_backupTimer, &QTimer::timeout, this, &DocumentTab::backUp);

    noteFile();
    m_worker->open();
}

void DocumentTab::documentEdited(std::shared_ptr<const DocumentInfo> info, bool pagesChanged)
{
    const bool outlineChanged = m_info->outline != info->outline;
    const std::vector<int> before = m_info->pageIds;
    m_info = std::move(info);
    if (pagesChanged)
        m_thumbnails->setPages(before, m_info->pageIds);
    m_view->documentEdited(m_info, pagesChanged); // 先に紙面をそろえる（減ったページの番号が残らないように）
    if (pagesChanged) {
        m_thumbnails->setCurrentPage(m_view->currentPage());
        m_search->restart();
    }
    m_thumbnails->markStale();
    if (outlineChanged)
        m_outline->setOutline(m_info->outline);
    if (m_markList->isVisible())
        m_worker->collectMarks();
    emit stateChanged();
}

void DocumentTab::writeReply(int page, const pdf::MarkInfo& mark)
{
    ToolDialog dialog(this, tr("返信"), tr("書き込む"));
    if (!mark.contents.empty())
        dialog.addNote(tr("%1：%2").arg(mark.author.empty() ? MarkPanel::typeName(mark) : QString::fromStdString(mark.author), QString::fromStdString(mark.contents).left(200)));
    auto* text = new QPlainTextEdit;
    text->setMinimumHeight(110);
    text->setAccessibleName(tr("返信"));
    dialog.body()->addWidget(text, 1);
    text->setFocus();
    if (!dialog.run() || text->toPlainText().trimmed().isEmpty())
        return;
    const int target = mark.replyTo ? mark.replyTo : mark.id;
    m_worker->edit([page, target, s = text->toPlainText().trimmed().toStdString(), author = StampLibrary::profile().name.toStdString()](pdf::Document& d) { pdf::addReply(d, page, target, s, author); });
}

void DocumentTab::setPath(const QString& path)
{
    m_path = path;
    m_recovery.reset();
    noteFile();
}

void DocumentTab::noteFile()
{
    const QFileInfo file(m_path);
    m_fileTime = file.lastModified();
    m_fileSize = file.size();
}

bool DocumentTab::changedOutside() const
{
    const QFileInfo file(m_path);
    return file.exists() && (file.lastModified() != m_fileTime || file.size() != m_fileSize);
}

bool DocumentTab::askOutsideOnce()
{
    const QDateTime time = QFileInfo(m_path).lastModified();
    return std::exchange(m_askedTime, time) != time;
}

void DocumentTab::backUp()
{
    if (!isModified())
        return;
    if (!m_recovery)
        m_recovery = std::make_unique<Recovery>(m_path);
    m_worker->copyTo(m_recovery->workFile());
}

QString DocumentTab::waitFor(const std::function<void()>& start)
{
    if (m_busy)
        return tr("前の保存がまだ終わっていません");
    m_busy = true;
    start();
    m_busy = false;
    return {};
}

QString DocumentTab::save(const QString& path)
{
    m_view->finishInput();
    QString error;
    const QString busy = waitFor([&] {
        QEventLoop loop;
        QObject receiver;
        connect(m_worker, &DocumentWorker::saved, &receiver, [&](const QString& p) {
            if (p == path)
                loop.quit();
        });
        connect(m_worker, &DocumentWorker::saveFailed, &receiver, [&](const QString& detail) {
            error = detail;
            loop.quit();
        });
        m_worker->save(path);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    });
    if (!busy.isEmpty())
        return busy;
    if (!error.isEmpty())
        return error;
    m_restored = false;
    m_backupTimer.stop();
    if (m_recovery)
        m_recovery->discard();
    if (path == m_path)
        noteFile();
    emit stateChanged();
    return {};
}

QString DocumentTab::perform(std::function<void(pdf::Document&)> task)
{
    m_view->finishInput();
    QString error;
    const QString busy = waitFor([&] {
        QEventLoop loop;
        QObject receiver;
        connect(m_worker, &DocumentWorker::performed, &receiver, [&](const QString& detail) {
            error = detail;
            loop.quit();
        });
        m_worker->perform(std::move(task));
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    });
    return busy.isEmpty() ? error : busy;
}

QString DocumentTab::writeCopy(const QString& path)
{
    m_view->finishInput();
    QString error;
    const QString busy = waitFor([&] {
        QEventLoop loop;
        QObject receiver;
        connect(m_worker, &DocumentWorker::copied, &receiver, [&](const QString& p, const QString& detail) {
            if (p != path)
                return;
            error = detail;
            loop.quit();
        });
        m_worker->copyTo(path);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    });
    return busy.isEmpty() ? error : busy;
}

DocumentTab::~DocumentTab()
{
    // 先に裏のスレッドを止め、消えていく画面に結果が届かないようにする
    delete m_worker;
}

QString DocumentTab::password() const { return m_worker->password(); }

QWidget* DocumentTab::buildPasswordPage()
{
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);
    auto* box = new QWidget;
    box->setFixedWidth(360);
    auto* layout = new QVBoxLayout(box);
    auto* title = new QLabel(tr("「%1」を開くには、パスワードが必要です").arg(QFileInfo(m_path).fileName()));
    title->setWordWrap(true);
    m_password = new QLineEdit;
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setAccessibleName(tr("パスワード"));
    m_passwordError = new QLabel(tr("パスワードが違います。もう一度入力してください"));
    m_passwordError->setWordWrap(true);
    QPalette red = m_passwordError->palette();
    red.setColor(QPalette::WindowText, theme::colors().seal);
    m_passwordError->setPalette(red);
    m_passwordError->hide();
    auto* button = new QPushButton(tr("開く"));
    layout->addWidget(title);
    layout->addWidget(m_password);
    layout->addWidget(m_passwordError);
    layout->addWidget(button, 0, Qt::AlignRight);
    outer->addWidget(box, 0, Qt::AlignCenter);
    const auto submit = [this] {
        setCurrentIndex(0);
        m_worker->open(m_password->text());
    };
    connect(button, &QPushButton::clicked, this, submit);
    connect(m_password, &QLineEdit::returnPressed, this, submit);
    return page;
}

void DocumentTab::showDocument(std::shared_ptr<const DocumentInfo> info)
{
    m_info = std::move(info);
    m_password->clear();
    m_thumbnails->setPageCount(int(m_info->sizes.size()));
    m_thumbnails->setCurrentPage(0);
    m_outline->setOutline(m_info->outline);
    setCurrentWidget(m_splitter);
    m_view->setDocument(m_worker, m_info);
    m_view->setLook(m_startLook);
    if (m_startPage > 0 && m_startPage < m_view->pageCount())
        m_view->goToPage(m_startPage);
    m_view->setFocus();
    emit opened();
}

void DocumentTab::showOutline() { m_sidebar->setCurrentWidget(m_outline); }

void DocumentTab::requestThumbnails()
{
    std::vector<int> pages = m_viewThumbnails;
    for (const int page : m_thumbnails->missing())
        if (std::find(pages.begin(), pages.end(), page) == pages.end())
            pages.push_back(page);
    if (pages == m_requested)
        return;
    m_requested = pages;
    m_worker->setWantedThumbnails(std::move(pages));
}

// 左の欄は、4 つのタブの名前がすべて見える幅より狭くしない
void DocumentTab::fitSidebar() { m_sidebar->setMinimumWidth(m_sidebar->tabBar()->sizeHint().width() + 4); }

void DocumentTab::showEvent(QShowEvent* event)
{
    QStackedWidget::showEvent(event);
    fitSidebar();
}

void DocumentTab::changeEvent(QEvent* event)
{
    QStackedWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        QMetaObject::invokeMethod(this, &DocumentTab::fitSidebar, Qt::QueuedConnection); // 中の部品に行き渡ってから測る
}

void DocumentTab::setSidebarVisible(bool visible) { m_sidebar->setVisible(visible); }

void DocumentTab::showSearch()
{
    m_sidebar->setCurrentWidget(m_search);
    m_search->focusInput();
}

void DocumentTab::findStep(int direction)
{
    if (m_search->count() == 0)
        showSearch();
    else
        m_search->step(direction);
}

} // namespace pagiseal::app
