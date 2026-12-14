// 開いている PDF のタブ。列の中で並べ替えるほか、外へ引き出して別のウィンドウに移せる
#pragma once

#include <QPointer>
#include <QTabWidget>

namespace pagiseal::app {

class DocumentTabs : public QTabWidget {
    Q_OBJECT
public:
    explicit DocumentTabs(QWidget* parent = nullptr);

signals:
    void pulledOut(QWidget* page, const QPoint& position); // タブの列から離れた場所で放した
    void menuRequested(int index, const QPoint& position);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool isOutside(const QPoint& position) const;

    QPointer<QWidget> m_dragged;
};

} // namespace pagiseal::app
