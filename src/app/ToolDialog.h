#pragma once

#include "app/BackgroundTask.h"
#include "core/pdf/Document.h"

#include <QDialog>

#include <functional>
#include <optional>
#include <vector>

class QDialogButtonBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QVBoxLayout;

namespace pagiseal::app {

class DocumentTab;
class StampLibrary;

// 道具が使うもの
struct ToolContext {
    const pdf::Context& context;
    QWidget* window = nullptr;
    DocumentTab* tab = nullptr; // 開いている PDF。なくてもよい道具では nullptr のことがある
    StampLibrary* stamps = nullptr;
    std::function<void(const QString&)> open; // 作った PDF を開く
};

// 項目を縦に並べ、下に［実行］［やめる］を置いた設定の画面
class ToolDialog : public QDialog {
    Q_OBJECT
public:
    ToolDialog(QWidget* parent, const QString& title, const QString& okText);
    QFormLayout* rows() const { return m_rows; }
    QVBoxLayout* body() const { return m_body; } // 項目の下
    QDialogButtonBox* buttons() const { return m_buttons; }
    QLabel* addNote(const QString& text);
    void addPages(const QString& initial, int count); // 対象のページ。決めたときに読み取る
    const std::vector<int>& pages() const { return m_pages; }
    std::function<bool()> check; // 決める前の確認。false なら閉じない
    bool run() { return exec() == Accepted; }

    void accept() override;

protected:
    void showEvent(QShowEvent* event) override;

private:
    QVBoxLayout* m_body;
    QFormLayout* m_rows;
    QDialogButtonBox* m_buttons;
    QLineEdit* m_pageText = nullptr;
    int m_count = 0;
    std::vector<int> m_pages;
};

// 開いている PDF の写しを使い、裏で時間のかかる処理をする。表示や編集の邪魔をしない
bool runWithCopy(const ToolContext& tools, const QString& title, const QString& label, int steps,
                 const std::function<void(pdf::Document&, TaskProgress&)>& task);

// 保存先を聞く。開いている PDF とは違う名前だけを受け付ける。やめたら空
QString askOutput(const ToolContext& tools, const QString& title, const QString& suffix, const QString& filter, const QString& extension);

QString pageList(const std::vector<int>& pages); // 1-3, 5
void showInfo(QWidget* parent, const QString& title, const QString& text);
bool confirm(QWidget* parent, const QString& title, const QString& text, const QString& yes);
QByteArray readFile(const QString& path);                          // 読めなければ例外
void writeFile(const QString& path, const QByteArray& data);       // 書けなければ例外
std::vector<unsigned char> toBytes(const QByteArray& data);
QByteArray toByteArray(const std::vector<unsigned char>& data);

} // namespace pagiseal::app
