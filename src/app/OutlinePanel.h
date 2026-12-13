#pragma once

#include "core/pdf/Document.h"

#include <QTreeWidget>

namespace pagiseal::app {

// しおりの一覧。名前の変更・追加・削除・ドラッグでの並べ替えができる
class OutlinePanel : public QTreeWidget {
    Q_OBJECT
public:
    explicit OutlinePanel(QWidget* parent = nullptr);
    void setOutline(const std::vector<pdf::OutlineItem>& items);
    void setCurrentPlace(int page) { m_page = page; } // 追加するしおりの行き先

signals:
    void placeChosen(int page, float y);
    void linkChosen(const QString& uri);
    void outlineEdited(const std::vector<pagiseal::pdf::OutlineItem>& items);

public slots:
    void addHere();

protected:
    void dropEvent(QDropEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    std::vector<pdf::OutlineItem> collect() const;
    void showMenu(const QPoint& position);
    void removeCurrent();
    int m_page = 0;
    bool m_loading = false;
    bool m_empty = true;
    bool m_adding = false; // 追加したしおりの名前を入力している
};

} // namespace pagiseal::app
