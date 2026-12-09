// builtin/file_dir/dir_format.cpp —— dir 兼容排版的实现（卷信息 / 时间戳 / 汇总行）。
#include "infra/tool/builtin/file_dir/dir_format.h"

#include "support/text_util.h"

#include <cstdio>
#include <ctime>

#ifdef _WIN32
#include <windows.h>
#endif

namespace agent::infra::builtin::file_dir {

namespace {

#ifdef _WIN32

// 取路径所在卷的根（"D:\" 或 "\\server\share\"）；失败返回空串。
// 🔴 不能用「先传 0 问长度」的两段式：本机 GetVolumePathNameW 会直接 ERROR_INVALID_PARAMETER。
std::wstring volumeRootOf(const std::wstring& wpath) {
    std::wstring root(1024, L'\0');
    if (!GetVolumePathNameW(wpath.c_str(), &root[0], 1024)) return std::wstring();
    const std::size_t end = root.find(L'\0');
    if (end != std::wstring::npos) root.resize(end);
    return root;
}

// 卷根 → 展示名（"D:\" → "D"；"\\srv\share\" → "\\srv\share"）。
std::string volumeDisplayName(const std::wstring& root) {
    if (root.size() >= 2 && root[1] == L':') return memoc::util::wideToUtf8(root.substr(0, 1));
    std::string s = memoc::util::wideToUtf8(root);
    while (!s.empty() && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}

// Unix 秒 → 本地 FILETIME（Windows 的绝对时间基准是 1601-01-01）。
FILETIME unixToFileTime(long long mtime) {
    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)(mtime + 11644473600LL) * 10000000ULL;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    return ft;
}

// 区域设置的短日期 / 短时间格式串（取不到 ⇒ 空串）。
std::wstring shortFormat(int which) {
    wchar_t buf[64] = {0};
    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, which, buf, 64)) return std::wstring();
    return std::wstring(buf);
}

// 把格式串里的「数字字段」补成两位（cmd 的 dir 就是这么排的：01/05、03:07）。
std::wstring padNumericFields(const std::wstring& fmt) {
    std::wstring out;
    bool in_literal = false;
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        const wchar_t c = fmt[i];
        if (c == L'\'') {
            in_literal = !in_literal;
            out.push_back(c);
            continue;
        }
        const bool is_pad = (c == L'M' || c == L'd' || c == L'H' || c == L'h' || c == L'm' ||
                             c == L's');
        if (in_literal || c == L'y' || !is_pad) {
            out.push_back(c);
            continue;
        }
        std::size_t run = 1;
        while (i + run < fmt.size() && fmt[i + run] == c) ++run;
        out.append(run >= 2 ? fmt.substr(i, run) : std::wstring(2, c));
        i += run - 1;
    }
    return out;
}

#endif

}  // namespace

std::string formatNumber(unsigned long long v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llu", v);
    const std::string digits(buf);
    std::string out;
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && (n - i) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

std::string formatTimestamp(long long mtime) {
#ifdef _WIN32
    const FILETIME utc = unixToFileTime(mtime);
    FILETIME local;
    if (!FileTimeToLocalFileTime(&utc, &local)) return std::string();
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&local, &st)) return std::string();
    const std::wstring dfmt = padNumericFields(shortFormat(LOCALE_SSHORTDATE));
    const std::wstring tfmt = padNumericFields(shortFormat(LOCALE_SSHORTTIME));
    wchar_t dbuf[64] = {0};
    wchar_t tbuf[64] = {0};
    if (dfmt.empty() || tfmt.empty()) return std::string();
    if (GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, dfmt.c_str(), dbuf, 64) <= 0) return std::string();
    if (GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, tfmt.c_str(), tbuf, 64) <= 0) return std::string();
    return memoc::util::wideToUtf8(dbuf) + "  " + memoc::util::wideToUtf8(tbuf);
#else
    const std::time_t t = (std::time_t)mtime;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y/%m/%d  %H:%M", &tmv);
    return std::string(buf);
#endif
}

VolumeInfo queryVolumeInfo(const std::string& abs_path) {
    VolumeInfo v;
#ifdef _WIN32
    const std::wstring wpath = memoc::util::utf8ToWide(abs_path);
    const std::wstring root = volumeRootOf(wpath);
    if (root.empty()) return v;
    wchar_t label[512] = {0};
    wchar_t fsname[512] = {0};
    DWORD serial = 0;
    DWORD max_comp = 0;
    DWORD flags = 0;
    if (!GetVolumeInformationW(root.c_str(), label, 512, &serial, &max_comp, &flags, fsname, 512)) {
        return v;
    }
    v.have_volume = true;
    v.volume_name = volumeDisplayName(root);
    v.label = memoc::util::wideToUtf8(label);
    wchar_t serial_buf[16] = {0};
    std::swprintf(serial_buf, 16, L"%04X-%04X", (serial >> 16) & 0xFFFF, serial & 0xFFFF);
    v.serial = memoc::util::wideToUtf8(serial_buf);
    ULARGE_INTEGER avail;
    if (GetDiskFreeSpaceExW(root.c_str(), &avail, nullptr, nullptr)) {
        v.free_bytes = (unsigned long long)avail.QuadPart;
    }
#endif
    return v;
}

std::string formatVolumeHeader(const VolumeInfo& v) {
    if (!v.have_volume) return std::string();
    std::string out = " Volume in drive " + v.volume_name;
    if (v.label.empty()) {
        out += " has no label.";
    } else {
        out += " is " + v.label;
    }
    out += "\n Volume Serial Number is " + v.serial;
    return out;
}

std::string formatEntryLine(const DirEntry& e) {
    std::string line = formatTimestamp(e.mtime);
    if (e.is_dir) {
        line += "    <DIR>          ";
    } else {
        std::string size = formatNumber(e.size);
        if (size.size() < 18) size.insert(0, 18 - size.size(), ' ');
        line += size;
        line += " ";
    }
    line += e.name;
    return line;
}

std::string formatDirectoryHeader(const std::string& abs_path) {
    return " Directory of " + abs_path;
}

std::string formatTotalHeader() {
    return "     Total Files Listed:";
}

std::string formatFileSummary(long long file_count, unsigned long long bytes) {
    std::string size = formatNumber(bytes);
    if (size.size() < 15) size.insert(0, 15 - size.size(), ' ');
    return "               " + std::to_string(file_count) + " File(s)" + size + " bytes";
}

std::string formatDirSummary(long long dir_count, unsigned long long free_bytes) {
    return "               " + std::to_string(dir_count) + " Dir(s)  " +
           formatNumber(free_bytes) + " bytes free";
}

}  // namespace agent::infra::builtin::file_dir
