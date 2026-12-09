// builtin/file_read/file_kind.h —— 文件类型判定：文本 / Markdown / SVG / 图片 / 二进制。
#pragma once

#include <string>

namespace agent::infra::builtin::file_read {

// 文件的「可读性类别」。
enum class FileKind {
    Text,       // 普通文本（源码、配置、日志…）
    Markdown,   // Markdown 文档
    Svg,        // SVG（XML 文本，可直接读源码）
    Image,      // 位图（png/jpg…）：给尺寸，不给像素
    Binary,     // 其它二进制（pdf/zip/exe…）：读不了
};

// 判定结果。
struct FileInfo {
    FileKind kind = FileKind::Text;
    std::string label;    // text / markdown / svg / image / binary
    long long bytes = 0;  // 文件字节数
    std::string detail;   // 补充信息（图片尺寸等）
};

// 判定文件类别（读文件头 + 扩展名 + 内容嗅探）；文件读不到 ⇒ kind=Text、bytes=0。
FileInfo inspectFile(const std::string& abs_path);

}  // namespace agent::infra::builtin::file_read
