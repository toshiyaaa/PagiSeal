#include "app/ToolDialog.h"

#include "app/DocumentTab.h"
#include "app/PageRange.h"
#include "app/Theme.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QVBoxLayout>

namespace pagiseal::app {

ToolDialog::ToolDialog(QWidget* parent, const QString& title, const QString& okText) : QDialog(parent)
{
    setWindowTitle(title);
    auto* outer = new QVBoxLayout(this);
    m_rows = new QFormLayout;
    m_rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    outer->addLayout(m_rows);
    m_body = new QVBoxLayout;
    outer->addLayout(m_body, 1);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    QPushButton* ok = nullptr;
    if (okText.isEmpty()) {
        m_buttons->button(QDialogButtonBox::Cancel)->setText(tr("閉じる"));
    } else {
        ok = m_buttons->addButton(okText, QDialogButtonBox::AcceptRole);
        m_buttons->button(QDialogButtonBox::Cancel)->setText(tr("やめる"));
    }
    outer->addWidget(m_buttons);
    if (ok)
        ok->setDefault(true); // 画面に入れたあとでないと効かない
    connect(m_buttons, &QDialogButtonBox::accepted, this, &ToolDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &ToolDialog::reject);
}

QLabel* ToolDialog::addNote(const QString& text)
{
    auto* label = new QLabel;
    label->setMinimumWidth(380);
    theme::setNote(label, text);
    m_body->addWidget(label);
    return label;
}

void ToolDialog::addPages(const QString& initial, int count)
{
    m_count = count;
    m_pageText = new QLineEdit(initial);
    m_pageText->setToolTip(tr("例：1-3, 5, 8-"));
    m_rows->addRow(tr("対象のページ"), m_pageText);
}

void ToolDialog::showEvent(QShowEvent* event)
{
    // 折り返す説明文があると、初めの高さが足りないことがある
    if (layout()->hasHeightForWidth())
        resize(width(), std::max(height(), layout()->totalHeightForWidth(width())));
    QDialog::showEvent(event);
}

void ToolDialog::accept()
{
    if (m_pageText) {
        const auto parsed = parsePages(m_pageText->text(), m_count);
        if (!parsed || parsed->empty()) {
            showInfo(this, windowTitle(), tr("対象のページを読み取れません。例：1-3, 5, 8-"));
            return;
        }
        m_pages = *parsed;
    }
    if (!check || check())
        QDialog::accept();
}

bool runWithCopy(const ToolContext& tools, const QString& title, const QString& label, int steps,
                 const std::function<void(pdf::Document&, TaskProgress&)>& task)
{
    QTemporaryDir folder;
    const QString copy = folder.filePath("copy.pdf");
    if (const QString error = tools.tab->writeCopy(copy); !error.isEmpty()) {
        QMessageBox::warning(tools.window, title, error);
        return false;
    }
    return runInBackground(tools.window, tools.context, title, label, steps,
                           [&, password = tools.tab->password().toStdString()](pdf::Context& context, TaskProgress& progress) {
                               pdf::Document document(context, toPath(copy), password);
                               task(document, progress);
                           });
}

QString askOutput(const ToolContext& tools, const QString& title, const QString& suffix, const QString& filter, const QString& extension)
{
    const QFileInfo original(tools.tab->path());
    QString path = original.absolutePath() + '/' + original.completeBaseName() + suffix + extension;
    while (true) {
        path = QFileDialog::getSaveFileName(tools.window, title, path, filter);
        if (path.isEmpty())
            return {};
        if (QFileInfo(path).suffix().isEmpty())
            path += extension;
        if (QFileInfo(path) != original)
            return path;
        showInfo(tools.window, title, ToolDialog::tr("開いているファイルとは違う名前にしてください"));
    }
}

QString pageList(const std::vector<int>& pages)
{
    QStringList parts;
    for (size_t i = 0; i < pages.size();) {
        size_t end = i;
        while (end + 1 < pages.size() && pages[end + 1] == pages[end] + 1)
            ++end;
        parts << (end > i ? QStringLiteral("%1-%2").arg(pages[i] + 1).arg(pages[end] + 1) : QString::number(pages[i] + 1));
        i = end + 1;
    }
    return parts.join(QStringLiteral(", "));
}

void showInfo(QWidget* parent, const QString& title, const QString& text) { QMessageBox::information(parent, title, text); }

bool confirm(QWidget* parent, const QString& title, const QString& text, const QString& yes)
{
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    const QPushButton* ok = box.addButton(yes, QMessageBox::AcceptRole);
    box.setEscapeButton(box.addButton(ToolDialog::tr("やめる"), QMessageBox::RejectRole));
    box.exec();
    return box.clickedButton() == ok;
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error(ToolDialog::tr("ファイルを読めません：%1").arg(QDir::toNativeSeparators(path)).toStdString());
    return file.readAll();
}

void writeFile(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        throw std::runtime_error(ToolDialog::tr("ファイルに書けません：%1").arg(QDir::toNativeSeparators(path)).toStdString());
}

std::vector<unsigned char> toBytes(const QByteArray& data) { return {data.begin(), data.end()}; }

QByteArray toByteArray(const std::vector<unsigned char>& data)
{
    return {reinterpret_cast<const char*>(data.data()), qsizetype(data.size())};
}

} // namespace pagiseal::app
