// 最近使ったファイルの一覧（名前・場所・最後に使った日時）
#pragma once

#include <QDateTime>
#include <QFrame>

class QListWidget;

namespace pagiseal::app {

struct RecentFile {
    QString path;
    QDateTime used; // 日時を覚えていない古い記録では無効
};

class RecentList : public QFrame {
    Q_OBJECT
public:
    explicit RecentList(QWidget* parent = nullptr);

    void setFiles(const QList<RecentFile>& files);

    // 「今日 14:05」「昨日 9:30」「12月10日（木） 14:05」「2025年12月10日 14:05」
    static QString timeText(const QDateTime& used, const QDateTime& now);
    // フォルダの場所。デスクトップなどは、エクスプローラーと同じ名前で見せる
    static QString placeText(const QString& path);

signals:
    void chosen(const QString& path);

private:
    QListWidget* m_list;
};

} // namespace pagiseal::app
