#include "app/SearchPanel.h"

#include "app/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace pagiseal::app {

SearchPanel::SearchPanel(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 0);

    m_input = new QLineEdit;
    m_input->setPlaceholderText(tr("探す文字を入力"));
    m_input->setToolTip(tr("全角と半角、大文字と小文字、空白と改行の違いは無視します"));
    m_input->setClearButtonEnabled(true);
    layout->addWidget(m_input);

    auto* row = new QHBoxLayout;
    m_status = new QLabel;
    m_status->setObjectName("searchStatus");
    m_status->setWordWrap(true);
    m_previous = new QToolButton;
    m_previous->setText(tr("前へ"));
    m_next = new QToolButton;
    m_next->setText(tr("次へ"));
    row->addWidget(m_status, 1);
    row->addWidget(m_previous);
    row->addWidget(m_next);
    layout->addLayout(row);

    m_list = new QListWidget;
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setAlternatingRowColors(true);
    m_list->setObjectName("hits");
    m_list->setWordWrap(true);
    m_list->setAccessibleName(tr("検索の結果"));
    layout->addWidget(m_list, 1);

    // 入力が止まってから探し始める
    auto* delay = new QTimer(this);
    delay->setSingleShot(true);
    delay->setInterval(300);
    const auto start = [this, delay] {
        delay->stop();
        clear();
        emit searchRequested(m_input->text());
    };
    connect(m_input, &QLineEdit::textChanged, delay, qOverload<>(&QTimer::start));
    connect(delay, &QTimer::timeout, this, start);
    connect(m_input, &QLineEdit::returnPressed, this, [this, delay, start] {
        if (delay->isActive())
            start();
        else
            step(1);
    });
    connect(m_previous, &QToolButton::clicked, this, [this] { step(-1); });
    connect(m_next, &QToolButton::clicked, this, [this] { step(1); });
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) {
            updateLabel();
            emit hitChosen(row);
        }
    });
    clear();
}

void SearchPanel::focusInput(const QString& text)
{
    if (!text.isEmpty())
        m_input->setText(text);
    m_input->setFocus();
    m_input->selectAll();
}

int SearchPanel::count() const { return m_list->count(); }

void SearchPanel::addHits(const std::vector<SearchHit>& hits)
{
    for (const SearchHit& hit : hits) {
        const QString line = (hit.before + u'【' + hit.match + u'】' + hit.after).simplified();
        new QListWidgetItem(tr("%1 ページ").arg(hit.page + 1) + u'\n' + line, m_list);
    }
    if (!m_chosen && m_list->count() > 0) {
        m_chosen = true;
        m_list->setCurrentRow(0);
    }
    updateLabel();
}

void SearchPanel::setProgress(int done, int total)
{
    m_done = done;
    m_pages = total;
    updateLabel();
}

void SearchPanel::clear()
{
    m_list->clear();
    m_done = m_pages = 0;
    m_chosen = false;
    updateLabel();
}

void SearchPanel::restart()
{
    clear();
    if (m_input->text().isEmpty())
        return;
    m_chosen = true;
    emit searchRequested(m_input->text());
}

void SearchPanel::step(int direction)
{
    const int n = m_list->count();
    if (n > 0)
        m_list->setCurrentRow((std::max(0, m_list->currentRow()) + direction + n) % n);
}

void SearchPanel::updateLabel()
{
    const int n = m_list->count();
    const bool searching = m_done < m_pages;
    QString text;
    if (n > 0)
        text = tr("%1／%2 件").arg(m_list->currentRow() + 1).arg(n);
    else if (m_pages > 0 && !searching)
        text = tr("見つかりません");
    if (searching)
        text += (text.isEmpty() ? QString() : QStringLiteral("  ")) + tr("検索中 %1%").arg(m_done * 100 / m_pages);
    m_status->setText(text);
    m_previous->setEnabled(n > 0);
    m_next->setEnabled(n > 0);
}

} // namespace pagiseal::app
