// dl_file.cpp —— .part 随机偏移写入 + 断点状态文件读写
#include "dl_file.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace agent::download::core {

namespace {

constexpr char kStateMagic[4] = {'D', 'L', 'S', 'T'};
constexpr uint32_t kStateVersion = 1;

#ifdef _WIN32
using NativeHandle = HANDLE;
inline const NativeHandle kBadHandle = INVALID_HANDLE_VALUE;

// UTF-8 → UTF-16（按字节直接加宽会把中文路径毁掉 ⇒ 必须走 Win32 转换）。
std::wstring toWide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    const int need = ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
    if (need <= 0) return std::wstring();
    std::wstring w((size_t)need, L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), &w[0], need);
    return w;
}

NativeHandle openNative(const std::string& path, std::string* err) {
    const std::wstring wpath = toWide(path);
    HANDLE h = ::CreateFileW(wpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == kBadHandle) {
        if (err) *err = "无法创建文件: " + path;
        return kBadHandle;
    }
    return h;
}

bool writeNative(NativeHandle h, long long offset, const char* data, size_t len, std::string* err) {
    OVERLAPPED ov{};
    ov.Offset = (DWORD)(offset & 0xFFFFFFFFLL);
    ov.OffsetHigh = (DWORD)(offset >> 32);
    DWORD written = 0;
    if (!::WriteFile(h, data, (DWORD)len, &written, &ov) || written != len) {
        if (err) *err = "写入文件失败（偏移 " + std::to_string(offset) + "）";
        return false;
    }
    return true;
}

bool preallocateNative(NativeHandle h, long long total, std::string* err) {
    LARGE_INTEGER li{};
    li.QuadPart = total;
    if (!::SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) {
        if (err) *err = "无法预分配文件空间";
        return false;
    }
    if (!::SetEndOfFile(h)) {
        if (err) *err = "无法预分配文件空间";
        return false;
    }
    return true;
}

void closeNative(NativeHandle h) { if (h != kBadHandle) ::CloseHandle(h); }
#else
// 句柄用 intptr_t：PartFile 把它存在 void* 里，用 int 会造成指针→整数截断。
using NativeHandle = intptr_t;
inline const NativeHandle kBadHandle = -1;

NativeHandle openNative(const std::string& path, std::string* err) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT, 0644);
    if (fd < 0) {
        if (err) *err = "无法创建文件: " + path;
        return kBadHandle;
    }
    return fd;
}

bool writeNative(NativeHandle h, long long offset, const char* data, size_t len, std::string* err) {
    const ssize_t n = ::pwrite(static_cast<int>(h), data, len, (off_t)offset);
    if (n < 0 || (size_t)n != len) {
        if (err) *err = "写入文件失败（偏移 " + std::to_string(offset) + "）";
        return false;
    }
    return true;
}

bool preallocateNative(NativeHandle h, long long total, std::string* err) {
    if (::ftruncate(static_cast<int>(h), (off_t)total) != 0) {
        if (err) *err = "无法预分配文件空间";
        return false;
    }
    return true;
}

void closeNative(NativeHandle h) { if (h != kBadHandle) ::close(static_cast<int>(h)); }
#endif

// 状态文件头（定长小端）。
struct StateHeader {
    char magic[4];
    uint32_t version;
    uint32_t flags;
    int64_t total;
    int64_t chunk_size;
    uint32_t chunk_count;
    uint32_t url_len;
};

}  // namespace

PartFile::~PartFile() { close(); }

bool PartFile::isOpen() const { return handle_ != nullptr; }

bool PartFile::open(const std::string& path, long long total, std::string* err) {
    close();
    NativeHandle h = openNative(path, err);
    if (h == kBadHandle) return false;
    handle_ = reinterpret_cast<void*>(h);
    path_ = path;
    if (total > 0 && !preallocateNative(h, total, err)) {
        close();
        return false;
    }
    return true;
}

bool PartFile::writeAt(long long offset, const char* data, size_t len, std::string* err) {
    if (!handle_) {
        if (err) *err = "文件未打开";
        return false;
    }
    if (len == 0) return true;
    return writeNative(reinterpret_cast<NativeHandle>(handle_), offset, data, len, err);
}

void PartFile::close() {
    if (!handle_) return;
    closeNative(reinterpret_cast<NativeHandle>(handle_));
    handle_ = nullptr;
}

bool loadState(const std::string& path, ResumeState* out, std::string* err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    StateHeader h{};
    in.read(h.magic, sizeof(h.magic));
    in.read(reinterpret_cast<char*>(&h.version), sizeof(h.version));
    in.read(reinterpret_cast<char*>(&h.flags), sizeof(h.flags));
    in.read(reinterpret_cast<char*>(&h.total), sizeof(h.total));
    in.read(reinterpret_cast<char*>(&h.chunk_size), sizeof(h.chunk_size));
    in.read(reinterpret_cast<char*>(&h.chunk_count), sizeof(h.chunk_count));
    in.read(reinterpret_cast<char*>(&h.url_len), sizeof(h.url_len));
    if (!in || std::memcmp(h.magic, kStateMagic, 4) != 0 || h.version != kStateVersion) {
        if (err) *err = "断点状态文件损坏";
        return false;
    }
    out->total = h.total;
    out->chunk_size = h.chunk_size;
    out->supports_range = (h.flags & 1u) != 0;
    out->url.resize(h.url_len);
    if (h.url_len) in.read(&out->url[0], h.url_len);
    out->chunk_done.assign(h.chunk_count, 0);
    for (uint32_t i = 0; i < h.chunk_count; ++i) {
        int64_t done = 0;
        in.read(reinterpret_cast<char*>(&done), sizeof(done));
        out->chunk_done[i] = done;
    }
    if (!in) {
        if (err) *err = "断点状态文件读取不完整";
        return false;
    }
    return true;
}

bool saveState(const std::string& path, const ResumeState& st, std::string* err) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (err) *err = "无法写入断点状态: " + path;
            return false;
        }
        StateHeader h{};
        std::memcpy(h.magic, kStateMagic, 4);
        h.version = kStateVersion;
        h.flags = st.supports_range ? 1u : 0u;
        h.total = st.total;
        h.chunk_size = st.chunk_size;
        h.chunk_count = static_cast<uint32_t>(st.chunk_done.size());
        h.url_len = static_cast<uint32_t>(st.url.size());
        out.write(h.magic, sizeof(h.magic));
        out.write(reinterpret_cast<const char*>(&h.version), sizeof(h.version));
        out.write(reinterpret_cast<const char*>(&h.flags), sizeof(h.flags));
        out.write(reinterpret_cast<const char*>(&h.total), sizeof(h.total));
        out.write(reinterpret_cast<const char*>(&h.chunk_size), sizeof(h.chunk_size));
        out.write(reinterpret_cast<const char*>(&h.chunk_count), sizeof(h.chunk_count));
        out.write(reinterpret_cast<const char*>(&h.url_len), sizeof(h.url_len));
        if (h.url_len) out.write(st.url.data(), h.url_len);
        for (long long done : st.chunk_done) {
            out.write(reinterpret_cast<const char*>(&done), sizeof(done));
        }
        out.flush();
        if (!out) {
            if (err) *err = "写入断点状态失败";
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        if (err) *err = "替换断点状态失败: " + ec.message();
        return false;
    }
    return true;
}

void removePart(const std::string& part_path, const std::string& state_path) {
    std::error_code ec;
    std::filesystem::remove(part_path, ec);
    std::filesystem::remove(state_path, ec);
    std::filesystem::remove(state_path + ".tmp", ec);
}

}  // namespace agent::download::core
