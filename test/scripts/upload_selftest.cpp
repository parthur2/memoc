// upload_selftest.cpp —— 上传附件链路的自测：标签解析 / 文本内联 / 图片 base64 / 10MB 上限。
#include "../../src/midware/upload/upload_files.h"
#include "../../src/midware/upload/upload_internal.h"
#include "../../src/utils/support/base64.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int g_fail = 0;

// 断言辅助：任一条不成立就记 FAIL 并打印期望值与实际值。
void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) {
        std::printf("PASS  %s\n", what);
    } else {
        std::printf("FAIL  %s%s%s\n", what, detail.empty() ? "" : " | ", detail.c_str());
        ++g_fail;
    }
}

// 写一个临时文件；返回绝对路径。
std::string writeTemp(const fs::path& dir, const std::string& name, const std::string& data) {
    fs::create_directories(dir);
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    f.close();
    return p.string();
}

// 造一张最小的真 PNG（1x1 像素）。
std::string tinyPng() {
    static const unsigned char kPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
        0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    return std::string(reinterpret_cast<const char*>(kPng), sizeof(kPng));
}

// 标签解析这一段：文本文件内联、图片收进 images。
void checkTags(const std::string& txtPath, const std::string& pngPath) {
    const std::string body = "看这个 <filelist src=\"" + txtPath + "\"></filelist> 还有 "
                             "<filelist type=\"img\" src=\"" + pngPath + "\"></filelist> 结束";
    const midware::upload::Resolved res = midware::upload::resolveFileList(body);
    check(res.text.find("hello from file") != std::string::npos, "文本文件内容内联进正文", res.text);
    check(res.text.find("<filelist") == std::string::npos, "标签本身被替换掉了", res.text);
    check(res.images.size() == 1, "图片进了 images 列表", std::to_string(res.images.size()));
    check(!res.images.empty() && res.images[0] == pngPath, "图片路径原样带出");
}

// 图片判定 + data URI 编码这一段。
void checkImageCodec(const std::string& txtPath, const std::string& pngPath) {
    check(midware::upload::isImageFile(pngPath), "PNG 被认成图片");
    check(!midware::upload::isImageFile(txtPath), "文本文件不被认成图片");
    check(midware::upload::imageMimeOf(pngPath) == "image/png", "PNG 的 mime 判对",
          midware::upload::imageMimeOf(pngPath));
    std::string uri;
    std::string note;
    check(midware::upload::fileToDataUri(pngPath, &uri, &note), "图片能转成 data URI");
    check(uri.rfind("data:image/png;base64,", 0) == 0, "data URI 的前缀带 png mime", uri.substr(0, 40));
}

// base64 往返 + 非法输入这一段。
void checkBase64() {
    const std::string raw = "abc\x00\xff\xfe中文";
    std::string decoded;
    check(memoc::util::base64Decode(memoc::util::base64Encode(raw), &decoded), "base64 能往返");
    check(decoded == raw, "base64 往返后字节一致");
    std::string bad;
    check(!memoc::util::base64Decode("!!!", &bad), "非法 base64 被判失败");
}

// 缺失文件 + 超 10MB 截断这一段。
void checkLimits(const fs::path& dir) {
    const midware::upload::Resolved miss = midware::upload::resolveFileList(
        "<filelist src=\"" + (dir / "nope.txt").string() + "\"></filelist>");
    check(miss.text.find("文件不存在") != std::string::npos, "缺失文件如实报出", miss.text);
    const std::string bigPath = writeTemp(dir, "big.txt", std::string(11u * 1024u * 1024u, 'A'));
    std::string bigText;
    std::string bigNote;
    check(midware::upload::fileToText(bigPath, &bigText, &bigNote), "超大文本文件能读");
    check(bigText.size() == midware::upload::kMaxFileBytes, "超大文本被截断到 10MB",
          std::to_string(bigText.size()));
    check(!bigNote.empty() && bigNote.find("10MB") != std::string::npos, "截断有说明", bigNote);
}

}  // namespace

// 主流程：标签解析 → 文本内联 → 图片进 images → 编码 → 大小上限。
int main() {
    const fs::path dir = fs::temp_directory_path() / "memoc_upload_selftest";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::string txtPath = writeTemp(dir, "note.txt", "hello from file");
    const std::string pngPath = writeTemp(dir, "shot.png", tinyPng());
    checkTags(txtPath, pngPath);
    checkImageCodec(txtPath, pngPath);
    checkBase64();
    checkLimits(dir);
    fs::remove_all(dir, ec);
    std::printf("\n== upload_selftest: FAIL %d ==\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}