// img_codec.cpp —— 图片判定（文件头）与超限图片的 jpeg 压缩。
#include "upload_internal.h"
#include "../../utils/support/path_util.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include "../../gdiplus_mini.h"
struct GpImage;
struct GpBitmap;
extern "C" int WINAPI GdipCreateBitmapFromFile(const WCHAR* filename, GpBitmap** bitmap);
extern "C" int WINAPI GdipSaveImageToFile(GpImage* image, const WCHAR* filename,
                                           const GUID* encoderClsid, const void* params);
extern "C" int WINAPI GdipDisposeImage(GpImage* image);
#endif

namespace midware {
namespace upload {
namespace {

// jpeg 编码器的 CLSID（GDI+ 内置）。
#ifdef _WIN32
const GUID kJpegClsid = {0x557cf406, 0x1a04, 0x11d3,
                         {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
#endif

// 读文件头 n 字节。
bool readHead(const std::string& path, size_t n, std::string* out) {
    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(path);
    if (!std::filesystem::exists(fp, ec) || ec) return false;
    std::ifstream f(fp, std::ios::binary);
    if (!f) return false;
    out->assign(n, '\0');
    f.read(&(*out)[0], static_cast<std::streamsize>(n));
    out->resize(static_cast<size_t>(f.gcount() < 0 ? 0 : f.gcount()));
    return true;
}

// GDI+ 打开图片并另存成 jpeg（临时文件落在上传目录里，存完即删）。
#ifdef _WIN32
bool saveAsJpeg(const std::string& path, const std::string& tmp, std::string* err) {
    GdiplusStartupInput_ gpsi;
    gpsi.GdiplusVersion = 1;
    gpsi.DebugEventCallback = nullptr;
    gpsi.SuppressBackgroundThread = FALSE;
    gpsi.SuppressExternalCodecs = FALSE;
    ULONG_PTR token = 0;
    if (GdiplusStartup(&token, &gpsi, nullptr) != 0) {
        *err = "GDI+ 启动失败";
        return false;
    }
    const std::wstring wsrc = memoc::util::utf8Path(path).wstring();
    GpBitmap* bmp = nullptr;
    const int rcOpen = GdipCreateBitmapFromFile(wsrc.c_str(), &bmp);
    if (rcOpen != 0 || !bmp) {
        GdiplusShutdown(token);
        *err = "GDI+ 打不开该图片";
        return false;
    }
    const std::wstring wtmp = memoc::util::utf8Path(tmp).wstring();
    const int rcSave = GdipSaveImageToFile(reinterpret_cast<GpImage*>(bmp), wtmp.c_str(),
                                           &kJpegClsid, nullptr);
    GdipDisposeImage(reinterpret_cast<GpImage*>(bmp));
    GdiplusShutdown(token);
    if (rcSave != 0) {
        *err = "GDI+ 存 jpeg 失败";
        return false;
    }
    return true;
}
#endif

// 扩展名兜底判定（文件头认不出时用）。
bool imageExtension(const std::string& path) {
    const std::string name = memoc::util::baseName(path);
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" ||
           ext == "bmp" || ext == "webp" || ext == "tif" || ext == "tiff";
}

}  // namespace

std::string imageMimeOf(const std::string& path) {
    std::string h;
    if (!readHead(path, 16, &h) || h.empty()) return "";
    const auto byte = [&h](size_t i) { return static_cast<unsigned char>(h[i]); };
    if (h.size() >= 8 && byte(0) == 0x89 && h.compare(1, 3, "PNG") == 0)
        return "image/png";
    if (h.size() >= 3 && byte(0) == 0xFF && byte(1) == 0xD8 && byte(2) == 0xFF)
        return "image/jpeg";
    if (h.size() >= 4 && h.compare(0, 4, "GIF8") == 0) return "image/gif";
    if (h.size() >= 2 && h[0] == 'B' && h[1] == 'M') return "image/bmp";
    if (h.size() >= 12 && h.compare(0, 4, "RIFF") == 0 && h.compare(8, 4, "WEBP") == 0)
        return "image/webp";
    if (h.size() >= 4 && (h.compare(0, 4, "II*\0") == 0 || h.compare(0, 4, "MM\0*") == 0))
        return "image/tiff";
    return "";
}

bool isImageFile(const std::string& path) {
    if (!imageMimeOf(path).empty()) return true;
    return imageExtension(path);
}

bool compressToJpeg(const std::string& path, std::string* out, std::string* err) {
#ifdef _WIN32
    const std::string tmp = upfilesDir() + "/_tmp_compress.jpg";
    std::error_code ec;
    std::filesystem::create_directories(memoc::util::utf8Path(upfilesDir()), ec);
    if (!saveAsJpeg(path, tmp, err)) {
        std::filesystem::remove(memoc::util::utf8Path(tmp), ec);
        return false;
    }
    std::ifstream f(memoc::util::utf8Path(tmp), std::ios::binary);
    std::string data;
    if (f) {
        data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(memoc::util::utf8Path(tmp), ec);
    if (data.empty()) {
        *err = "压缩产物为空";
        return false;
    }
    *out = data;
    return true;
#else
    (void)path;
    (void)out;
    *err = "当前平台不支持图片压缩";
    return false;
#endif
}

}  // namespace upload
}  // namespace midware
