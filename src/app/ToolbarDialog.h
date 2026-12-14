// ボタンの列の並び・出すもの・大きさを、利用者が決める画面
#pragma once

#include "app/ToolDialog.h"

#include <QIcon>

class QComboBox;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace pagiseal::app {

struct ToolChoice {
    QString id, name, group;
    QIcon icon;
};

// 1 つの列
struct ToolRow {
    QString key, title;
    QStringList plan, defaults;
    std::vector<ToolChoice> choices; // この列に置ける道具のすべて
};

class ToolbarDialog : public ToolDialog {
    Q_OBJECT
public:
    ToolbarDialog(std::vector<ToolRow> rows, const QString& first, int iconSize, QWidget* parent);

signals:
    // 変えるたびに知らせ、後ろの画面にすぐ出す
    void rowChosen(const QString& key);
    void planChanged(const QString& key, const QStringList& ids);
    void iconSizeChanged(int size);

private:
    ToolRow& row();
    void showRow();
    void fillChoices();
    QListWidgetItem* itemFor(const QString& id) const;
    void store();
    void add();
    void remove();
    void addGap();
    void shift(int by);
    void updateButtons();

    std::vector<ToolRow> m_toolRows;
    QComboBox* m_which;
    QLineEdit* m_filter;
    QListWidget *m_choices, *m_shown;
    QPushButton *m_add, *m_remove, *m_up, *m_down;
    bool m_loading = false;
};

} // namespace pagiseal::app
