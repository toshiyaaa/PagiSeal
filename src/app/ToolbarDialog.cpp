#include "app/ToolbarDialog.h"

#include "app/Theme.h"
#include "app/ToolStrip.h"

#include <QAbstractItemModel>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace pagiseal::app {

ToolbarDialog::ToolbarDialog(std::vector<ToolRow> rows, const QString& first, int iconSize, QWidget* parent)
    : ToolDialog(parent, tr("ボタンの並びと大きさ"), tr("決定")), m_toolRows(std::move(rows))
{
    auto* size = new QComboBox;
    size->addItems({tr("小さい"), tr("標準"), tr("大きい")});
    size->setCurrentIndex(iconSize);
    this->rows()->addRow(tr("アイコンの大きさ"), size);
    connect(size, &QComboBox::currentIndexChanged, this, &ToolbarDialog::iconSizeChanged);
    m_which = new QComboBox;
    m_which->setObjectName("toolRow");
    for (const ToolRow& r : m_toolRows)
        m_which->addItem(r.title, r.key);
    m_which->setCurrentIndex(std::max(0, m_which->findData(first)));
    this->rows()->addRow(tr("変える列"), m_which);

    auto* columns = new QHBoxLayout;
    body()->addLayout(columns, 1);
    const auto list = [&](const QString& title, const QString& name) {
        auto* column = new QVBoxLayout;
        auto* label = new QLabel(title);
        label->setObjectName("panelTitle");
        column->addWidget(label);
        auto* widget = new QListWidget;
        widget->setObjectName(name);
        widget->setIconSize({theme::kToolIcon, theme::kToolIcon});
        widget->setMinimumSize(370, 420);
        columns->addLayout(column, 1);
        return std::pair(column, widget);
    };
    const auto button = [this](const QString& text, auto run) {
        auto* b = new QPushButton(text);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, run);
        return b;
    };
    const auto [left, choices] = list(tr("加えられるボタン"), "toolChoices");
    m_choices = choices;
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("名前で探す"));
    m_filter->setClearButtonEnabled(true);
    left->addWidget(m_filter);
    left->addWidget(m_choices, 1);
    auto* middle = new QVBoxLayout;
    middle->addStretch();
    middle->addWidget(m_add = button(tr("加える →"), [this] { add(); }));
    middle->addWidget(m_remove = button(tr("← 外す"), [this] { remove(); }));
    middle->addStretch();
    columns->insertLayout(1, middle);
    const auto [right, shown] = list(tr("今出ているボタン（上から順に、左から並びます）"), "toolPlan");
    m_shown = shown;
    m_shown->setDragDropMode(QAbstractItemView::InternalMove);
    m_shown->setDefaultDropAction(Qt::MoveAction);
    right->addWidget(m_shown, 1);
    auto* order = new QHBoxLayout;
    order->addWidget(m_up = button(tr("前へ"), [this] { shift(-1); }));
    order->addWidget(m_down = button(tr("後ろへ"), [this] { shift(1); }));
    order->addWidget(button(tr("すき間を入れる"), [this] { addGap(); }));
    right->addLayout(order);

    addNote(tr("右の一覧は、マウスで引いても並べ替えられます。画面の幅に入りきらないボタンは、［ほかの道具］の中に入ります。"));
    auto* reset = buttons()->addButton(tr("この列をはじめに戻す"), QDialogButtonBox::ResetRole);
    reset->setAutoDefault(false);
    connect(reset, &QPushButton::clicked, this, [this] {
        row().plan = row().defaults;
        showRow();
        emit planChanged(row().key, row().plan);
    });

    connect(m_which, &QComboBox::currentIndexChanged, this, [this] {
        showRow();
        emit rowChosen(row().key);
    });
    connect(m_filter, &QLineEdit::textChanged, this, &ToolbarDialog::fillChoices);
    connect(m_choices, &QListWidget::itemDoubleClicked, this, [this] { add(); });
    connect(m_shown, &QListWidget::itemDoubleClicked, this, [this] { remove(); });
    connect(m_choices, &QListWidget::currentRowChanged, this, &ToolbarDialog::updateButtons);
    connect(m_shown, &QListWidget::currentRowChanged, this, &ToolbarDialog::updateButtons);
    // マウスで並べ替えたとき。入れ替えが終わってから読み取る
    auto* settled = new QTimer(this);
    settled->setSingleShot(true);
    settled->setInterval(0);
    connect(settled, &QTimer::timeout, this, &ToolbarDialog::store);
    const auto moved = [this, settled] {
        if (!m_loading)
            settled->start();
    };
    connect(m_shown->model(), &QAbstractItemModel::rowsMoved, this, moved);
    connect(m_shown->model(), &QAbstractItemModel::rowsInserted, this, moved);
    connect(m_shown->model(), &QAbstractItemModel::rowsRemoved, this, moved);
    showRow();
}

ToolRow& ToolbarDialog::row() { return m_toolRows[size_t(std::max(0, m_which->currentIndex()))]; }

QListWidgetItem* ToolbarDialog::itemFor(const QString& id) const
{
    QListWidgetItem* item = nullptr;
    if (id == ToolStrip::kGapId) {
        item = new QListWidgetItem(tr("──  すき間  ──"));
    } else {
        const auto& choices = m_toolRows[size_t(std::max(0, m_which->currentIndex()))].choices;
        const auto found = std::ranges::find(choices, id, &ToolChoice::id);
        if (found == choices.end())
            return nullptr;
        item = new QListWidgetItem(found->icon, found->name);
    }
    item->setData(Qt::UserRole, id);
    return item;
}

void ToolbarDialog::showRow()
{
    m_loading = true;
    m_shown->clear();
    for (const QString& id : row().plan)
        if (QListWidgetItem* item = itemFor(id))
            m_shown->addItem(item);
    m_loading = false;
    fillChoices();
}

// まだ出していないものを、種類ごとに並べる
void ToolbarDialog::fillChoices()
{
    const QString wanted = m_filter->text().normalized(QString::NormalizationForm_KC).trimmed();
    m_choices->clear();
    QString group;
    for (const ToolChoice& c : row().choices) {
        if (row().plan.contains(c.id) || !c.name.contains(wanted, Qt::CaseInsensitive))
            continue;
        if (c.group != group) {
            group = c.group;
            auto* head = new QListWidgetItem(group);
            head->setFlags(Qt::ItemIsEnabled);
            head->setForeground(theme::colors().accent);
            m_choices->addItem(head);
        }
        m_choices->addItem(itemFor(c.id));
    }
    updateButtons();
}

void ToolbarDialog::store()
{
    QStringList ids;
    for (int i = 0; i < m_shown->count(); ++i)
        ids << m_shown->item(i)->data(Qt::UserRole).toString();
    if (ids == row().plan)
        return;
    row().plan = ids;
    fillChoices();
    emit planChanged(row().key, ids);
}

void ToolbarDialog::add()
{
    const QListWidgetItem* from = m_choices->currentItem();
    if (!from || from->data(Qt::UserRole).toString().isEmpty())
        return;
    QListWidgetItem* item = itemFor(from->data(Qt::UserRole).toString());
    const int at = m_shown->currentRow() < 0 ? m_shown->count() : m_shown->currentRow() + 1; // 選んでいるものの後ろ
    m_shown->insertItem(at, item);
    m_shown->setCurrentItem(item);
    store();
}

void ToolbarDialog::remove()
{
    delete m_shown->takeItem(m_shown->currentRow());
    store();
    updateButtons();
}

void ToolbarDialog::addGap()
{
    QListWidgetItem* item = itemFor(ToolStrip::kGapId);
    m_shown->insertItem(m_shown->currentRow() < 0 ? m_shown->count() : m_shown->currentRow() + 1, item);
    m_shown->setCurrentItem(item);
    store();
}

void ToolbarDialog::shift(int by)
{
    const int from = m_shown->currentRow(), to = from + by;
    if (from < 0 || to < 0 || to >= m_shown->count())
        return;
    QListWidgetItem* item = m_shown->takeItem(from);
    m_shown->insertItem(to, item);
    m_shown->setCurrentItem(item);
    store();
}

void ToolbarDialog::updateButtons()
{
    const QListWidgetItem* from = m_choices->currentItem();
    const int at = m_shown->currentRow();
    m_add->setEnabled(from && !from->data(Qt::UserRole).toString().isEmpty());
    m_remove->setEnabled(at >= 0);
    m_up->setEnabled(at > 0);
    m_down->setEnabled(at >= 0 && at < m_shown->count() - 1);
}

} // namespace pagiseal::app
