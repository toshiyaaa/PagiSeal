#include "app/StampPanel.h"

#include "app/StampEditor.h"
#include "app/StampLibrary.h"
#include "app/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace pagiseal::app {

using stamp::StampTemplate;

namespace {

constexpr QSize kPicture{94, 74};

QIcon picture(const StampTemplate& s, const stamp::StampValues& values, double ratio)
{
    QPixmap pixmap(kPicture * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::white);
    QPainter p(&pixmap);
    const stamp::Drawing d = stamp::render(s, values);
    // 大きさの違いが分かるよう、小さい印鑑は拡大しすぎない
    const double k = std::min({(kPicture.width() - 10) / d.size.width(), (kPicture.height() - 10) / d.size.height(), 1.7});
    p.translate((kPicture.width() - d.size.width() * k) / 2, (kPicture.height() - d.size.height() * k) / 2);
    p.scale(k, k);
    d.paint(p);
    p.end();
    QIcon icon;
    // 選んだときに色を付けない（印影の色が変わって見えるため）
    icon.addPixmap(pixmap, QIcon::Normal);
    icon.addPixmap(pixmap, QIcon::Selected);
    return icon;
}

} // namespace

StampPanel::StampPanel(StampLibrary* library, QWidget* parent) : QWidget(parent), m_library(library)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    auto* title = new QLabel(tr("印鑑の一覧"));
    title->setObjectName("panelTitle");
    layout->addWidget(title);
    auto* hint = new QLabel(theme::note(tr("印鑑をクリックしてから、紙面の押す場所をクリックします。")));
    hint->setObjectName("quiet");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* top = new QHBoxLayout;
    auto* create = new QPushButton(tr("作る・読み込む"));
    auto* menu = new QMenu(create);
    menu->addAction(tr("文字を入れて作る…"), this, &StampPanel::createFromText);
    menu->addAction(tr("画像から作る…"), this, &StampPanel::createFromImage);
    menu->addSeparator();
    menu->addAction(tr("印鑑のファイルを読み込む…"), this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("印鑑のファイルを読み込む"), {}, tr("PagiSeal の印鑑 (*.pagistamp)"));
        if (file.isEmpty())
            return;
        try {
            const int count = m_library->importFrom(file);
            QMessageBox::information(this, tr("印鑑"), tr("%1 個の印鑑を取り込みました").arg(count));
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("印鑑"), QString::fromUtf8(e.what()));
        }
    });
    menu->addAction(tr("自分の印鑑をファイルに書き出す…"), this, [this] {
        if (m_library->own().empty()) {
            QMessageBox::information(this, tr("印鑑"), tr("自分で作った印鑑がまだありません"));
            return;
        }
        QString file = QFileDialog::getSaveFileName(this, tr("自分の印鑑をファイルに書き出す"), tr("印鑑.pagistamp"), tr("PagiSeal の印鑑 (*.pagistamp)"));
        if (file.isEmpty())
            return;
        try {
            m_library->exportTo(file, m_library->own());
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("印鑑"), QString::fromUtf8(e.what()));
        }
    });
    create->setMenu(menu);
    top->addWidget(create, 1);
    layout->addLayout(top);

    m_filter = new QComboBox;
    m_filter->setAccessibleName(tr("印鑑の種類"));
    const std::pair<QString, const char*> filters[] = {{tr("すべて"), ""},
                                                       {tr("最近使った印鑑"), "recent"},
                                                       {tr("自分の印鑑"), "mine"},
                                                       {tr("受領・受付（日時入り）"), "receipt"},
                                                       {tr("確認・承認（日付と氏名）"), "approval"},
                                                       {tr("処理（日付入り）"), "process"},
                                                       {tr("取り扱い"), "handling"},
                                                       {tr("書類の種類"), "document"}};
    for (const auto& [text, key] : filters)
        m_filter->addItem(text, QString::fromLatin1(key));
    layout->addWidget(m_filter);

    m_list = new QListWidget;
    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setIconSize(kPicture);
    m_list->setSpacing(3);
    m_list->setUniformItemSizes(true);
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setAccessibleName(tr("印鑑の一覧"));
    layout->addWidget(m_list, 1);

    m_fixedDate = new QCheckBox(tr("日時を指定する"));
    m_fixedDate->setToolTip(tr("印を付けないときは、押したときの日時が入ります"));
    m_date = new QDateTimeEdit(QDateTime::currentDateTime());
    m_date->setCalendarPopup(true);
    m_date->setDisplayFormat("yyyy/MM/dd HH:mm");
    m_date->setEnabled(false);
    m_keep = new QCheckBox(tr("続けて押す"));
    layout->addWidget(m_fixedDate);
    layout->addWidget(m_date);
    layout->addWidget(m_keep);

    connect(m_fixedDate, &QCheckBox::toggled, this, [this](bool on) {
        m_date->setEnabled(on);
        if (on)
            m_date->setDateTime(QDateTime::currentDateTime());
        refresh();
    });
    connect(m_date, &QDateTimeEdit::dateTimeChanged, this, &StampPanel::refresh);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &StampPanel::refresh);
    connect(m_library, &StampLibrary::changed, this, &StampPanel::refresh);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { choose(item->data(Qt::UserRole).toString()); });
    connect(m_list, &QListWidget::customContextMenuRequested, this, &StampPanel::showMenu);
    refresh();
}

bool StampPanel::keepStamping() const { return m_keep->isChecked(); }

stamp::StampValues StampPanel::values(const QString& fileName, const QString& id) const
{
    const StampLibrary::Profile p = StampLibrary::profile();
    return {m_fixedDate->isChecked() ? m_date->dateTime() : QDateTime::currentDateTime(), p.name, p.department, p.company, fileName,
            StampLibrary::nextSerial(id)};
}

std::optional<StampTemplate> StampPanel::current() const
{
    const QListWidgetItem* item = m_list->currentItem();
    return item ? m_library->find(item->data(Qt::UserRole).toString()) : std::nullopt;
}

void StampPanel::refresh()
{
    const QString selected = m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
    const QString filter = m_filter->currentData().toString();
    const QStringList recent = m_library->recent();
    std::vector<StampTemplate> list = m_library->all();
    if (filter == "recent" || filter.isEmpty())
        // 最近使った順に、先頭へ
        std::ranges::stable_sort(list, {}, [&](const StampTemplate& s) {
            const qsizetype i = recent.indexOf(s.id);
            return i < 0 ? recent.size() : i;
        });
    const QSignalBlocker block(m_list);
    m_list->clear();
    for (const StampTemplate& s : list) {
        if (filter == "recent" ? !recent.contains(s.id) : !filter.isEmpty() && s.category != filter)
            continue;
        auto* item = new QListWidgetItem(picture(s, values(tr("ファイル名"), s.id), devicePixelRatioF()), s.name);
        item->setData(Qt::UserRole, s.id);
        item->setToolTip(tr("%1（%2 × %3 mm）").arg(s.name).arg(s.width).arg(s.height));
        item->setSizeHint({kPicture.width() + 8, kPicture.height() + fontMetrics().height() + 14});
        m_list->addItem(item);
        if (s.id == selected)
            m_list->setCurrentItem(item);
    }
}

void StampPanel::choose(const QString& id)
{
    const auto s = m_library->find(id);
    if (!s)
        return;
    const StampLibrary::Profile p = StampLibrary::profile();
    // 氏名が入る印鑑なのにまだ設定がないときは、先に聞く
    if ((s->uses("name") && p.name.isEmpty()) || (s->uses("department") && p.department.isEmpty())
        || (s->uses("company") && p.company.isEmpty())) {
        if (!editProfile(this))
            return;
        refresh();
    }
    emit stampChosen(*s);
}

void StampPanel::edit(const StampTemplate& s)
{
    StampEditor editor(s, values(tr("ファイル名"), s.id), window());
    if (editor.exec() != QDialog::Accepted)
        return;
    try {
        m_library->save(editor.stamp());
        if (!m_filter->currentData().toString().isEmpty())
            m_filter->setCurrentIndex(m_filter->findData("mine"));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("印鑑"), QString::fromUtf8(e.what()));
    }
}

void StampPanel::setProfile()
{
    if (editProfile(this))
        refresh();
}

void StampPanel::chooseSeam()
{
    if (const auto s = current())
        emit seamRequested(*s);
    else
        QMessageBox::information(this, tr("割印"), tr("先に、右の一覧で印鑑をクリックして選んでください"));
}

void StampPanel::createFromText() { edit(StampEditor::newText()); }

void StampPanel::createFromImage()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("印鑑の画像を選ぶ"), {}, tr("画像 (*.png *.jpg *.jpeg *.bmp *.webp *.svg *.tif *.tiff)"));
    if (file.isEmpty())
        return;
    StampTemplate s;
    s.shape = stamp::Shape::Image;
    StampEditor editor(s, values({}, {}), window());
    if (!editor.loadImage(file)) {
        QMessageBox::warning(this, tr("印鑑"), tr("この画像は読み込めません"));
        return;
    }
    if (editor.exec() != QDialog::Accepted)
        return;
    try {
        m_library->save(editor.stamp());
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("印鑑"), QString::fromUtf8(e.what()));
    }
}

void StampPanel::showMenu(const QPoint& position)
{
    const QListWidgetItem* item = m_list->itemAt(position);
    const auto s = item ? m_library->find(item->data(Qt::UserRole).toString()) : std::nullopt;
    if (!s)
        return;
    const bool own = s->category == "mine";
    QMenu menu(this);
    menu.addAction(tr("この印鑑を押す"), this, [&] { choose(s->id); });
    menu.addAction(tr("割印として押す…"), this, [&] { emit seamRequested(*s); });
    menu.addSeparator();
    if (own)
        menu.addAction(tr("編集…"), this, [&] { edit(*s); });
    menu.addAction(own ? tr("複製して作る…") : tr("これを元に作る…"), this, [&] {
        StampTemplate copy = *s;
        copy.id.clear();
        copy.name = tr("%1 のコピー").arg(copy.name);
        edit(copy);
    });
    if (s->uses("serial"))
        menu.addAction(tr("連番を 1 に戻す"), this, [&] {
            StampLibrary::setNextSerial(s->id, 1);
            refresh();
        });
    if (own) {
        menu.addSeparator();
        menu.addAction(tr("削除"), this, [&] {
            QMessageBox box(QMessageBox::Question, tr("印鑑"), tr("「%1」を削除しますか？").arg(s->name), QMessageBox::NoButton, this);
            const QPushButton* yes = box.addButton(tr("削除する"), QMessageBox::DestructiveRole);
            box.addButton(tr("やめる"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() != yes)
                return;
            try {
                m_library->remove(s->id);
            } catch (const std::exception& e) {
                QMessageBox::warning(this, tr("印鑑"), QString::fromUtf8(e.what()));
            }
        });
    }
    menu.exec(m_list->mapToGlobal(position));
}

} // namespace pagiseal::app
