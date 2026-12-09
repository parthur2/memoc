// runtime_extract.cpp —— 归档解压与静默安装（Windows 走系统 tar.exe；其它平台走 tar / unzip）
#include "runtime_extract.h"

#include "../../utils/process.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <sstream>

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;

/// 子进程最长等待（毫秒）：静默安装最慢的一档给 5 分钟。
const unsigned long kInstallTimeoutMs = 300000;

/// 跑一个子进程并等它退出；返回退出码（-1 = 起不来 / 超时）。
int runTool(const std::string& exe, const std::string& args, bool capture, unsigned long timeoutMs,
            std::string* output) {
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = capture;
    opt.tag = "runtime.install";
    proc::Proc p = proc::StartU8(exe, args, opt);
    if (p.pid == 0) return -1;
    unsigned long code = 0;
    if (!proc::WaitExit(p, timeoutMs, &code)) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        return -1;
    }
    if (capture && output) {
        std::string chunk;
        while (proc::ReadFrom(p, chunk, false, 200)) {
            if (chunk.empty()) break;
            *output += chunk;
        }
    }
    proc::Close(p);
    return static_cast<int>(code);
}

/// 找可用的解压工具（Windows 优先系统自带的 tar.exe）。
std::string findTarExe() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {0};
    const DWORD n = GetEnvironmentVariableW(L"SystemRoot", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        const std::string cand = memoc::util::wideToUtf8(buf) + "/System32/tar.exe";
        std::error_code ec;
        if (fs::exists(memoc::util::utf8Path(cand), ec)) return cand;
    }
    return "tar.exe";
#else
    return "tar";
#endif
}

/// 归档是不是 zip（按后缀判断，决定用 tar 还是 unzip）。
bool isZipArchive(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot + 1);
    for (auto& c : ext) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return ext == "zip";
}

}  // namespace

bool stripTopDir(const std::string& destDir, std::string* err) {
    std::error_code ec;
    const fs::path root = memoc::util::utf8Path(destDir);
    if (!fs::exists(root, ec)) {
        if (err) *err = "目标目录不存在：" + destDir;
        return false;
    }
    fs::directory_iterator it(root, ec);
    if (ec) {
        if (err) *err = "目标目录不可读：" + destDir;
        return false;
    }
    const fs::directory_iterator end;
    if (it == end) return true;
    const fs::path only = *it;
    std::error_code ec2;
    if (!fs::is_directory(only, ec2)) return true;
    if (std::distance(it, end) != 1) return true;
    for (const auto& child : fs::directory_iterator(only, ec2)) {
        if (ec2) break;
        fs::rename(child.path(), root / child.path().filename(), ec2);
        if (ec2) {
            if (err) *err = "剥顶层目录失败：" + child.path().string();
            return false;
        }
    }
    fs::remove(only, ec2);
    return true;
}

bool extractArchive(const std::string& archive, const std::string& destDir, std::string* err) {
    std::error_code ec;
    fs::create_directories(memoc::util::utf8Path(destDir), ec);
    if (ec) {
        if (err) *err = "建目录失败：" + destDir;
        return false;
    }
    std::string output;
    int code = -1;
    if (isZipArchive(archive)) {
#ifdef _WIN32
        const std::string args = "-xf \"" + archive + "\" -C \"" + destDir + "\"";
        code = runTool(findTarExe(), args, true, 300000, &output);
#else
        const std::string args = "-q -o \"" + archive + "\" -d \"" + destDir + "\"";
        code = runTool("unzip", args, true, 300000, &output);
#endif
    } else {
        const std::string args = "-xf \"" + archive + "\" -C \"" + destDir + "\"";
        code = runTool(findTarExe(), args, true, 300000, &output);
    }
    if (code != 0) {
        if (err) *err = "解压失败（退出码 " + std::to_string(code) + "）" + output;
        return false;
    }
    return stripTopDir(destDir, err);
}

bool runSilentInstaller(const std::string& exePath, const std::string& argsTpl,
                         const std::string& targetDir, std::string* err) {
    std::string args = argsTpl;
    const size_t pos = args.find("{dir}");
    if (pos != std::string::npos) args.replace(pos, 5, targetDir);
    const int code = runTool(exePath, args, false, kInstallTimeoutMs, nullptr);
    if (code == 0 || code == 3010) return true;
    if (err) *err = "安装器退出码 " + std::to_string(code);
    return false;
}

}  // namespace midware::runtime
