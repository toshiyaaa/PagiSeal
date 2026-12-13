#include "app/CombineDialog.h"

#include "app/ImageFile.h"
#include "app/BackgroundTask.h"
#include "app/DocumentWorker.h"
#include "app/PageRange.h"
#include "core/pdf/Pages.h"

#include <QBuffer>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace pagiseal::app {

namespace {
constexpr int kPath = Qt::UserRole, kPassword = Qt::UserRole + 1, kPages = Qt::UserRole + 2;
constexpr pdf::PageSize kA4{595.276f, 841.89f};
} // namespace

bool askPassword(QWidget* parent, const pdf::Context& context, const QString& path, QString* password, int* pages)
{
    const std::unique_ptr<pdf::Context> own = context.clone();
    while (true) {
        try {
            *pages = pdf::Document(*own, toPath(path), password->toStdString()).pageCount();
            return true;
        } catch (const pdf::PasswordError&) {
            bool ok = false;
            *password = QInputDialog::getText(parent, CombineDialog::tr("パスワード"),
                                              CombineDialog::tr("「%1」を開くためのパスワード：").arg(QFileInfo(path).fileName()), QLineEdit::Password, {}, &ok);
            if (!ok)
                return false;
        } catch (const std::exception&) {
            QMessageBox::warning(parent, CombineDialog::tr("開けませんでした"),
                                 CombineDialog::tr("「%1」は読み込めません").arg(QFileInfo(path).fileName()));
            return false;
        }
    }
}

CombineDialog::CombineDialog(const pdf::Context& context, QWidget* parent) : QDialog(parent), m_context(context)
{
    setWindowTitle(tr("PDF と画像をまとめる"));
    setAcceptDrops(true);
    resize(680, 440);
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("上から順に 1 つの PDF にします。この画面にファイルを置いても追加できます"));
    layout->addWidget(hint);
    auto* columns = new QHBoxLayout;
    layout->addLayout(columns, 1);
    m_files = new QTableWidget(0, 2);
    m_files->setHorizontalHeaderLabels({tr("ファイル"), tr("ページ")});
    m_files->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_files->setColumnWidth(1, 140);
    m_files->verticalHeader()->hide();
    m_files->setSelectionBehavior(QAbstractItemView::SelectRows);
    columns->addWidget(m_files, 1);
    auto* buttons = new QVBoxLayout;
    columns->addLayout(buttons);
    const auto button = [&](const QString& text, auto run) {
        auto* b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, run);
        buttons->addWidget(b);
    };
    button(tr("追加…"), [this] {
        addFiles(QFileDialog::getOpenFileNames(this, tr("まとめるファイルを選ぶ"), {}, tr("PDF と画像 (*.pdf *.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp)")));
    });
    button(tr("上へ"), [this] { move(-1); });
    button(tr("下へ"), [this] { move(1); });
    button(tr("外す"), [this] { m_files->removeRow(m_files->currentRow()); });
    buttons->addStretch(1);
    m_outline = new QCheckBox(tr("ファイル名のしおりを付ける"));
    m_outline->setChecked(true);
    m_a4 = new QCheckBox(tr("画像は A4 の大きさにそろえる"));
    m_a4->setChecked(true);
    layout->addWidget(m_outline);
    layout->addWidget(m_a4);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setText(tr("まとめる"));
    box->button(QDialogButtonBox::Cancel)->setText(tr("やめる"));
    layout->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        if (m_files->rowCount() == 0) {
            QMessageBox::information(this, windowTitle(), tr("先にファイルを追加してください"));
            return;
        }
        for (int i = 0; i < m_files->rowCount(); ++i)
            if (const int count = m_files->item(i, 0)->data(kPages).toInt(); !parsePages(m_files->item(i, 1)->text(), count)) {
                m_files->setCurrentCell(i, 1);
                QMessageBox::information(this, windowTitle(), tr("ページの指定を読み取れません。1 から %1 の番号で入力してください").arg(count));
                return;
            }
        accept();
    });
}

void CombineDialog::addFiles(const QStringList& files)
{
    for (const QString& file : files) {
        QString password;
        int pages = 1;
        if (isImageFile(file)) {
            QImageReader reader(file);
            if (!reader.canRead()) {
                QMessageBox::warning(this, windowTitle(), tr("「%1」は読み込めません").arg(QFileInfo(file).fileName()));
                continue;
            }
            pages = std::max(1, reader.imageCount());
        } else if (!askPassword(this, m_context, file, &password, &pages)) {
            continue;
        }
        const int row = m_files->rowCount();
        m_files->insertRow(row);
        auto* name = new QTableWidgetItem(QFileInfo(file).fileName());
        name->setData(kPath, file);
        name->setData(kPassword, password);
        name->setData(kPages, pages);
        name->setToolTip(QDir::toNativeSeparators(file));
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        m_files->setItem(row, 0, name);
        m_files->setItem(row, 1, new QTableWidgetItem(pages == 1 ? QStringLiteral("1") : QStringLiteral("1-%1").arg(pages)));
    }
}

void CombineDialog::move(int direction)
{
    const int from = m_files->currentRow(), to = from + direction;
    if (from < 0 || to < 0 || to >= m_files->rowCount())
        return;
    for (int c = 0; c < 2; ++c) {
        QTableWidgetItem *a = m_files->takeItem(from, c), *b = m_files->takeItem(to, c);
        m_files->setItem(to, c, a);
        m_files->setItem(from, c, b);
    }
    m_files->setCurrentCell(to, 0);
}

bool CombineDialog::combine(const QString& output)
{
    struct Part {
        QString path, title;
        std::string password;
        std::vector<int> pages;
    };
    std::vector<Part> parts;
    for (int i = 0; i < m_files->rowCount(); ++i) {
        const QTableWidgetItem* item = m_files->item(i, 0);
        const QString path = item->data(kPath).toString();
        parts.push_back({path, m_outline->isChecked() ? QFileInfo(path).completeBaseName() : QString(), item->data(kPassword).toString().toStdString(),
                         parsePages(m_files->item(i, 1)->text(), item->data(kPages).toInt()).value_or(std::vector<int>())});
    }
    const bool a4 = m_a4->isChecked();
    return runInBackground(parentWidget(), m_context, windowTitle(), tr("まとめています…"), int(parts.size()) + 1,
                           [&](pdf::Context& context, TaskProgress& progress) {
                               pdf::Document target(context);
                               for (size_t i = 0; i < parts.size(); ++i) {
                                   if (!progress.step(int(i)))
                                       return;
                                   const int at = target.pageCount();
                                   if (isImageFile(parts[i].path)) {
                                       std::vector<pdf::OutlineItem> outline = target.outline();
                                       int next = at;
                                       QImageReader reader(parts[i].path);
                                       reader.setAutoTransform(true);
                                       const QByteArray type = reader.format();
                                       for (const int page : parts[i].pages) {
                                           QFile file(parts[i].path);
                                           QByteArray data;
                                           // JPEG と PNG は、画質を変えずにそのまま入れる
                                           if ((type == "jpeg" || type == "png") && file.open(QIODevice::ReadOnly)) {
                                               data = file.readAll();
                                           } else {
                                               reader.jumpToImage(page);
                                               const QImage image = reader.read();
                                               if (image.isNull())
                                                   throw std::runtime_error(tr("「%1」は読み込めません").arg(QFileInfo(parts[i].path).fileName()).toStdString());
                                               QBuffer buffer(&data);
                                               buffer.open(QIODevice::WriteOnly);
                                               image.save(&buffer, "PNG");
                                           }
                                           pdf::insertImagePage(target, next++, {data.begin(), data.end()}, a4 ? kA4 : pdf::PageSize{});
                                       }
                                       if (!parts[i].title.isEmpty()) {
                                           outline.push_back({parts[i].title.toStdString(), 0, at, 0, false, {}});
                                           pdf::setOutline(target, outline);
                                       }
                                   } else {
                                       pdf::Document source(context, toPath(parts[i].path), parts[i].password);
                                       pdf::insertPages(target, at, source, parts[i].pages, parts[i].title.toStdString());
                                   }
                               }
                               if (progress.step(int(parts.size())))
                                   target.exportTo(toPath(output), {});
                           });
}

void CombineDialog::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void CombineDialog::dropEvent(QDropEvent* event)
{
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile())
            files << url.toLocalFile();
    event->acceptProposedAction();
    addFiles(files);
}

} // namespace pagiseal::app
