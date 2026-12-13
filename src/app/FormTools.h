#pragma once

#include "app/ToolDialog.h"
#include "core/pdf/Form.h"

namespace pagiseal::app {

void placeField(const ToolContext& tools, pdf::FieldType type); // 紙面を囲んで、欄を作る
void editField(const ToolContext& tools, int page, const pdf::Field& field);
void detectFields(const ToolContext& tools);
void orderFields(const ToolContext& tools);

void exportForm(const ToolContext& tools); // CSV か XFDF
void importForm(const ToolContext& tools);
void mergeForm(const ToolContext& tools);  // CSV の 1 行ごとに PDF を作る
void clearForm(const ToolContext& tools);
void flattenForm(const ToolContext& tools);

using FormValues = std::vector<std::pair<std::string, std::string>>;
QByteArray toCsv(const std::vector<QStringList>& rows);
std::vector<QStringList> fromCsv(const QByteArray& data); // UTF-8 か Shift_JIS
QByteArray toXfdf(const FormValues& values);
FormValues fromXfdf(const QByteArray& data); // 読めなければ例外

} // namespace pagiseal::app
