// 画面の色・大きさ・余白は、すべてここで決める
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QLabel;

namespace pagiseal::app::theme {

enum class Mode { System, Light, Dark };

struct Colors {
    QColor window, panel, text, mutedText, line, accent, onAccent;
    QColor canvas, pageEdge;                     // PDF の紙面のまわり
    QColor selection, match, currentMatch, seal; // 紙面に重ねる色（乗算）
    QColor bar, raised, hover, field, chosen;    // 一番上と下の帯、道具の列、触れたとき、入力欄、選んでいるもの
};

void apply(Mode mode);
Mode savedMode();
void saveMode(Mode mode);
const Colors& colors();
const Colors& light(); // 紙面（いつも白い）の上に描くものの色
bool isDark();

// 説明の文。行の間を広げて読みやすくする
QString note(const QString& text);
// 折り返す説明文を入れる。行の数が変わっても、文字が切れない高さにする
void setNote(QLabel* label, const QString& text);

// 画面の文字の大きさ。0 = 標準、1 = 大きい、2 = とても大きい
int savedTextSize();
void saveTextSize(int size);

// resources/icons の線画を、画面の色で描いたアイコン
QIcon icon(const QString& name);

// 道具の列のボタンの絵の大きさ。0 = 小さい、1 = 標準、2 = 大きい
int savedIconSize();
void saveIconSize(int size);
int toolIcon();

constexpr int kToolIcon = 26;
constexpr int kPageMargin = 14;
constexpr int kPadding = 12;
constexpr int kSidebarWidth = 250;
constexpr int kPanelWidth = 300;
constexpr int kThumbnailSize = 150;
constexpr int kWelcomeWidth = 760;
constexpr int kAboutWidth = 680;
constexpr int kAboutIcon = 168;

} // namespace pagiseal::app::theme
