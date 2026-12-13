#pragma once

#include "core/pdf/Document.h"

#include <string>
#include <vector>

namespace pagiseal::pdf {

struct Attachment {
    int index = 0;
    std::string name;
    std::string type; // MIME
    int64_t size = 0;
    int64_t modified = 0;
};
std::vector<Attachment> listAttachments(const Document& document);
std::vector<unsigned char> attachmentData(const Document& document, int index);
void addAttachment(Document& document, const std::string& name, const std::string& type, const std::vector<unsigned char>& data);
void removeAttachment(Document& document, int index);

// PDF/A-2b（長期保存用の形式）にして書き出す。戻り値は、形式に合わせられなかった点の説明（空なら問題は見つからなかった）
std::vector<std::string> writeArchive(const Document& document, const std::filesystem::path& output);
// 今の文書の簡易検査
std::vector<std::string> checkArchive(const Document& document);

} // namespace pagiseal::pdf
