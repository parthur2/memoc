// upload_files.cpp —— 上传目录、原始字节落盘、<filelist> 标签解析编排。
#include "upload_internal.h"
#include "../../utils/support/path_util.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace midware {
namespace upload {
namespace {

// 附件块的正文分隔行（与前端 attachBlocks.js / TUI 同形）。
const char kSepOpen[] = "===== 文件内容开始 =====";
const char kSepClose[] = "===== 文件内容结束 =====";

// 路径 → UTF-8 字符串（C++20 的 u8string 不是 std::string，要显式转）。
std::string pathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// 可执行文件所在目录（上传目录的锚点）。
std::string exeDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {0};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::string();
    const int len = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return std::string();
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, -1, &out[0], len, nullptr, nullptr);
    return out;
#else
    std::error_code ec;
    const std::filesystem::path self =
        std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return std::string();
    return pathToUtf8(self.parent_path());
#endif
}

// 上传目录的绝对路径（<exeDir>/memoc/tmp/upfiles）。
std::filesystem::path uploadDirPath() {
    return std::filesystem::path(exeDir()) / "memoc" / "tmp" / "upfiles";
}

// 文件名净化：只留末段名里的字母数字与少数符号，长度封顶 64。
std::string sanitizeName(const std::string& name) {
    std::string base = name;
    const size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    std::string out;
    for (char c : base) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        out += ok ? c : '_';
    }
    if (out.empty()) out = "paste";
    if (out.size() > 64) out = out.substr(out.size() - 64);
    return out;
}

// 生成不撞名的文件名：<stem>_<毫秒>_<序号><ext>。
std::string uniqueName(const std::string& name) {
    const std::string clean = sanitizeName(name);
    const size_t dot = clean.rfind('.');
    const std::string stem = (dot == std::string::npos || dot == 0) ? clean : clean.substr(0, dot);
    const std::string ext = (dot == std::string::npos || dot == 0) ? "" : clean.substr(dot);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    static int seq = 0;
    return stem + "_" + std::to_string(ms) + "_" + std::to_string(++seq) + ext;
}

// 文本附件块（与前端 buildAttachBlock 同形）。
std::string buildAttachBlock(const std::string& name, const std::string& path,
                              const std::string& text, bool truncated, size_t bytes) {
    std::string s = "[附件] " + name + "（" + path + "）\n";
    s += kSepOpen;
    s += "\n";
    s += text;
    if (truncated) {
        const size_t kb = bytes / 1024 > 0 ? bytes / 1024 : 1;
        s += "\n…（已截断到 " + std::to_string(kb) + " KB）";
    }
    s += "\n";
    s += kSepClose;
    s += "\n";
    return s;
}

// 解析单个标签：图片收进 images，文本文件内容内联正文。
std::string resolveOne(const FileRef& ref, Resolved* out) {
    if (ref.path.empty()) return "[附件] （标签缺少 src）";
    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(ref.path);
    if (!std::filesystem::exists(fp, ec) || ec)
        return "[附件] " + memoc::util::baseName(ref.path) + "（文件不存在：" + ref.path + "）";
    if (isImageFile(ref.path)) {
        out->images.push_back(ref.path);
        return "[附件图片] " + memoc::util::baseName(ref.path) + "（随本轮以图片形式发送）";
    }
    std::string text;
    std::string note;
    if (!fileToText(ref.path, &text, &note))
        return "[附件] " + memoc::util::baseName(ref.path) + "（读取失败）";
    if (!note.empty()) out->notes.push_back(note);
    if (looksBinary(text))
        return "[附件] " + memoc::util::baseName(ref.path) + "（二进制文件，内容未并入）";
    return buildAttachBlock(memoc::util::baseName(ref.path), ref.path, text,
                             !note.empty(), kMaxFileBytes);
}

}  // namespace

std::string upfilesDir() {
    const std::filesystem::path dir = uploadDirPath();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return pathToUtf8(dir);
}

bool saveUploadedBytes(const std::string& raw, const std::string& name,
                       std::string* out_path, std::string* err) {
    const std::filesystem::path dir = uploadDirPath();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        *err = "建不了上传目录：" + pathToUtf8(dir);
        return false;
    }
    const std::filesystem::path target = dir / uniqueName(name);
    std::ofstream f(memoc::util::utf8Path(pathToUtf8(target)),
                    std::ios::binary | std::ios::trunc);
    if (!f) {
        *err = "写不了上传文件：" + pathToUtf8(target);
        return false;
    }
    f.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    f.flush();
    if (!f) {
        *err = "写上传文件失败：" + pathToUtf8(target);
        return false;
    }
    *out_path = pathToUtf8(target);
    return true;
}

std::vector<std::string> imagesToDataUris(const std::vector<std::string>& paths,
                                          bool support_vision, std::string* note) {
    std::vector<std::string> out;
    std::string msgs;
    for (const std::string& p : paths) {
        std::string uri;
        std::string n;
        if (!fileToDataUri(p, &uri, &n)) {
            msgs += memoc::util::baseName(p) + " 读取失败；";
            continue;
        }
        if (!n.empty()) msgs += n + "（" + memoc::util::baseName(p) + "）；";
        out.push_back(uri);
    }
    if (!out.empty() && !support_vision) {
        const size_t n = out.size();
        out.clear();
        msgs = "当前模型不支持图片输入，本轮 " + std::to_string(n) +
               " 张图片未随消息发送（可按路径用文件工具读取）；";
    }
    if (note) *note = msgs;
    return out;
}

Resolved resolveFileList(const std::string& text) {
    Resolved out;
    out.text = text;
    size_t pos = 0;
    while (pos < out.text.size()) {
        size_t begin = 0;
        size_t end = 0;
        FileRef ref;
        if (!nextFileListTag(out.text, pos, &begin, &end, &ref)) break;
        const std::string repl = resolveOne(ref, &out);
        out.text = out.text.substr(0, begin) + repl + out.text.substr(end);
        pos = begin + repl.size();
    }
    return out;
}

}  // namespace upload
}  // namespace midware
