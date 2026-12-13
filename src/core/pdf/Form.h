#pragma once

#include "core/pdf/Marks.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pagiseal::pdf {

enum class FieldType { Text, Check, Radio, Combo, List, Button, Signature };

// フォームの欄。座標はページの左上が原点（pt）
struct Field {
    int id = 0;
    FieldType type = FieldType::Text;
    fz_rect area{};
    std::string name;
    std::string label; // 画面に出す説明
    std::string value; // 一覧で複数を選んでいるときは改行で区切る
    std::vector<std::pair<std::string, std::string>> options; // 書き出す値と、見せる文字
    bool checked = false;
    std::string onState; // チェックしたときの値
    bool readOnly = false, required = false, multiline = false, password = false, comb = false;
    bool multiSelect = false, editable = false, signedField = false;
    int maxLength = 0;
    int align = 0;      // 0 左、1 中央、2 右（縦書きでは上・中央・下）
    bool vertical = false; // 縦書き。PDF の規格にはないので、PagiSeal の印として持つ
    float fontSize = 0; // 0 なら欄に合わせる
    uint32_t color = 0x111111;
    int64_t border = 0x7A8499; // -1 なら枠なし
    int64_t fill = -1;         // -1 なら塗らない
    std::string calculate;     // 計算・書式のスクリプト
    std::string format;
};

// 欄の見た目を作る。検索できる値は別に持つので、文字は図形でよい
using FieldPainter = std::function<Appearance(const Field&)>;

std::vector<Field> listFields(const Document& document, int page);
bool hasXfa(const Document& document); // 対象外の形式（動的フォーム）が入っている

// 値を入れる。決まりに合わない値は受け付けず、false を返す
bool setFieldValue(Document& document, int page, int id, const std::string& value, const FieldPainter& painter);
// 文字の大きさ（0 なら欄に合わせる）と向きだけを変える
void setFieldStyle(Document& document, int page, int id, float size, bool vertical, const FieldPainter& painter);
void toggleField(Document& document, int page, int id);
void resetForm(Document& document);

// 名前と値の組をまとめて入れる。入れた数を返す
int fillForm(Document& document, const std::vector<std::pair<std::string, std::string>>& values, const FieldPainter& painter);

// 欄を作る・変える・消す。戻り値は新しい欄の id
int addField(Document& document, int page, Field field, const FieldPainter& painter);
void updateField(Document& document, int page, const Field& field, const FieldPainter& painter);
void deleteField(Document& document, int page, int id);

// Tab キーで移る順番を、ids の順にする
void orderFields(Document& document, int page, const std::vector<int>& ids);

// 罫線で囲まれた空の場所や、下線だけの記入欄、□ を探す
std::vector<Field> findFieldPlaces(const Document& document, int page);

} // namespace pagiseal::pdf
