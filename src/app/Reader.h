#pragma once

#include "app/ToolDialog.h"

#include <QObject>
#include <QPointer>
#include <QStringList>

class QTextToSpeech;

namespace pagiseal::app {

class DocumentTab;

// PC に入っている音声で、紙面の文字を読み上げる
class Reader : public QObject {
    Q_OBJECT
public:
    explicit Reader(QObject* parent = nullptr);
    bool isReading() const { return m_tab != nullptr; }
    // 選んでいる文字か、今のページから最後までを読む。読めなければ理由を返す（空なら成功）
    QString start(DocumentTab* tab, const QString& engine = {});
    void stop();

signals:
    void changed();

private:
    void next();

    QTextToSpeech* m_speech = nullptr;
    QString m_engine;
    QPointer<DocumentTab> m_tab;
    QStringList m_waiting; // これから読む文
    int m_page = -1;       // 次に読むページ。-1 なら続けて読まない
};

// 読みやすい長さの文に分ける。紙面の折り返しはつなぐ
QStringList sentencesOf(const QString& text);

} // namespace pagiseal::app
