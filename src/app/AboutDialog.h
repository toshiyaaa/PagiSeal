// PagiSeal について（名前と版、ライセンス、使っている部品）
#pragma once

#include <QDialog>

class QLabel;

namespace pagiseal::app {

class AboutDialog : public QDialog {
    Q_OBJECT
public:
    explicit AboutDialog(QWidget* parent = nullptr);

    // 開く文書の場所。アプリと一緒に入れたものがなければ、中に持っているものを一時フォルダに書き出す。できなければ空
    static QString documentPath(const QString& resource, const QString& fileName);

private:
    void openUrl(const QUrl& url, const QString& name);

    QLabel* m_status;
};

} // namespace pagiseal::app
