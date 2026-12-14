#pragma once

#include "app/PageDialogs.h"

#include <QObject>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace pagiseal::app {

class DocumentTab;

// 「ページ」メニューの操作
class PageActions : public QObject {
    Q_OBJECT
public:
    PageActions(const pdf::Context& context, std::function<DocumentTab*()> current, QWidget* window);
    void fill(QMenu* menu) const;
    const std::vector<QAction*>& actions() const { return m_actions; }
    void refreshIcons();
    void attach(DocumentTab* tab, QObject* link); // サムネイルの操作をつなぐ。link を消すと外れる

signals:
    void openRequested(const QString& path); // 作った PDF を開く

private:
    QAction* add(const QString& text, const QString& shortText, const QString& icon, void (PageActions::*run)(DocumentTab*));
    void separator() { m_actions.push_back(nullptr); }
    std::vector<int> targets(DocumentTab* tab) const;
    PageSample sample(DocumentTab* tab) const;

    void rotateRight(DocumentTab* tab);
    void rotateLeft(DocumentTab* tab);
    void remove(DocumentTab* tab);
    void duplicate(DocumentTab* tab);
    void extract(DocumentTab* tab);
    void insertBlank(DocumentTab* tab);
    void insertFiles(DocumentTab* tab);
    void replace(DocumentTab* tab);
    void split(DocumentTab* tab);
    void crop(DocumentTab* tab);
    void uncrop(DocumentTab* tab);
    void numbers(DocumentTab* tab);
    void watermark(DocumentTab* tab);
    void background(DocumentTab* tab);
    void move(DocumentTab* tab, const std::vector<int>& pages, int before);
    void insert(DocumentTab* tab, const QStringList& files, int at, const std::vector<int>& replaced);
    void draw(DocumentTab* tab, const Overlay& overlay);

    const pdf::Context& m_context;
    std::function<DocumentTab*()> m_current;
    QWidget* m_window;
    std::vector<QAction*> m_actions; // nullptr は区切り線
    std::vector<std::pair<QAction*, QString>> m_icons;
};

} // namespace pagiseal::app
