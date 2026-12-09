// upload_files.h —— 上传附件 / 粘贴板文件：标签解析、落盘、编码入口。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace midware {
namespace upload {

// 单个附件在请求里的最终形态（绝对路径 + 类型标记）。
struct FileRef {
    std::string path;
    std::string type;
};

// 一条消息解析后的产物：正文（标签已替换）+ 要下发的图片路径 + 处理说明。
struct Resolved {
    std::string text;
    std::vector<std::string> images;
    std::vector<std::string> notes;
};

// 单个附件的字节上限（10MB）：图片超了压 jpg，其它超了截断。
constexpr std::size_t kMaxFileBytes = 10u * 1024u * 1024u;

// 上传目录：<exeDir>/memoc/tmp/upfiles（粘贴 / 拖入的原始字节落这里）。
std::string upfilesDir();

// 解析正文里的 <filelist ...></filelist> 标签：图片收进 images，文本文件内容内联。
Resolved resolveFileList(const std::string& text);

// 保存原始字节到上传目录；成功写 *out_path（绝对路径）。
bool saveUploadedBytes(const std::string& raw, const std::string& name,
                       std::string* out_path, std::string* err);

// 文件 → data URI（图片 base64；>10MB 先压 jpg）。成功返回 true。
bool fileToDataUri(const std::string& path, std::string* out_uri, std::string* note);

// 文件 → 文本（>10MB 截断）。成功返回 true。
bool fileToText(const std::string& path, std::string* out_text, std::string* note);

// 是不是图片（文件头判定，扩展名只做兜底）。
bool isImageFile(const std::string& path);

// 一批图片路径 → data URI 列表；support_vision=false 时不下发（*note 写明原因）。
std::vector<std::string> imagesToDataUris(const std::vector<std::string>& paths,
                                          bool support_vision, std::string* note);

// 图片的 mime（按文件头判定；认不出 ⇒ 空串）。
std::string imageMimeOf(const std::string& path);

// 压缩图片成 jpeg（成功返回 true，*out 是 jpeg 字节）。
bool compressToJpeg(const std::string& path, std::string* out, std::string* err);

}  // namespace upload
}  // namespace midware
