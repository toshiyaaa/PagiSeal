#pragma once

#include "core/pdf/Context.h"

#include <QDialog>

class QCheckBox;
class QTableWidget;

namespace pagiseal::app {

// 複数の PDF と画像を、1 つの PDF にまとめる画面
class CombineDialog : public QDialog {
    Q_OBJECT
public:
    CombineDialog(const pdf::Context& context, QWidget* parent = nullptr);
    void addFiles(const QStringList& files);
    bool combine(const QString& output);

private:
    void move(int direction);
    const pdf::Context& m_context;
    QTableWidget* m_files;
    QCheckBox* m_outline;
    QCheckBox* m_a4;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
};

// PDF を開くためのパスワードを聞く。いらなければ空のまま true
bool askPassword(QWidget* parent, const pdf::Context& context, const QString& path, QString* password, int* pages);

} // namespace pagiseal::app
