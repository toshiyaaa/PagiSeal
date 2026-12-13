#pragma once

#include "app/DocumentWorker.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QToolButton;

namespace pagiseal::app {

class SearchPanel : public QWidget {
    Q_OBJECT
public:
    explicit SearchPanel(QWidget* parent = nullptr);

    void focusInput(const QString& text = {});
    void addHits(const std::vector<SearchHit>& hits);
    void setProgress(int done, int total);
    void clear();
    void step(int direction);
    int count() const;
    void restart(); // 内容が変わったので、今の言葉で探し直す（画面は動かさない）

signals:
    void searchRequested(const QString& text);
    void hitChosen(int index);

private:
    void updateLabel();

    QLineEdit* m_input;
    QLabel* m_status;
    QListWidget* m_list;
    QToolButton* m_previous;
    QToolButton* m_next;
    int m_total = 0;
    int m_done = 0, m_pages = 0;
    bool m_chosen = false;
};

} // namespace pagiseal::app
