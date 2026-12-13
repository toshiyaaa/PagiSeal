#pragma once

#include "core/pdf/Marks.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace pagiseal::app {

// すべてのページの注釈の一覧
class MarkPanel : public QWidget {
    Q_OBJECT
public:
    explicit MarkPanel(QWidget* parent = nullptr);
    void setMarks(const std::vector<std::pair<int, pdf::MarkInfo>>& marks);
    static QString typeName(const pdf::MarkInfo& mark);
    QTreeWidget* list() const { return m_tree; }

signals:
    void markChosen(int page, const pagiseal::pdf::MarkInfo& mark);
    void marksWanted(); // 見える状態になったので、最新の一覧がほしい
    void replyRequested(int page, const pagiseal::pdf::MarkInfo& mark);
    void deleteRequested(const std::vector<std::pair<int, int>>& marks); // ページと id
    void exportRequested();
    void importRequested();

protected:
    void showEvent(QShowEvent* event) override;

private:
    void rebuild();
    bool matches(const pdf::MarkInfo& mark) const;
    std::vector<size_t> chosen() const;
    void showMenu(const QPoint& at);

    std::vector<std::pair<int, pdf::MarkInfo>> m_marks;
    QComboBox* m_kind;
    QComboBox* m_author;
    QLineEdit* m_text;
    QTreeWidget* m_tree;
    QLabel* m_count;
};

} // namespace pagiseal::app
