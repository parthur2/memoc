// runtime_system.cpp —— 系统语言环境探测：找可执行文件 + 跑一次抽版本号
#include "runtime_system.h"

#include "runtime_env.h"

#include "../../utils/process.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <thread>

namespace midware::runtime {

namespace fs = std::filesystem;

namespace {

/// PATH 分隔符（Windows 用 ; ，POSIX 用 :）。
#ifdef _WIN32
const char kPathSep = ';';
#else
const char kPathSep = ':';
#endif

/// 路径归一：统一成 '/' 分隔 + 去掉尾部分隔符（比较目录前缀时要用）。
std::string normPath(const std::string& p) {
    std::string out = p;
    for (auto& c : out) {
        if (c == '\\') c = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

/// 目录是否在某个根下面（用于排除 memoc 自己管的目录）。
bool underRoot(const std::string& dir, const std::string& root) {
    const std::string d = normPath(dir);
    const std::string r = normPath(root);
    if (r.empty()) return false;
    if (d == r) return true;
    return d.rfind(r + "/", 0) == 0;
}

/// 从相对路径取文件名（go/bin/go.exe → go.exe）。
std::string fileNameOf(const std::string& rel) {
    const size_t pos = rel.find_last_of("/\\");
    return pos == std::string::npos ? rel : rel.substr(pos + 1);
}

/// 拼平台原生的可执行文件路径。
/// 🔴 **不能用前斜杠**：cmd.exe 用 "C:/Windows/System32/cmd.exe" 启动会报
///    「系统找不到指定的路径」（node / python 宽容所以不露馅 ⇒ 很难查）。
std::string nativePath(const std::string& dir, const std::string& name) {
#ifdef _WIN32
    std::string d = dir;
    for (auto& c : d) {
        if (c == '/') c = '\\';
    }
    return d + "\\" + name;
#else
    return dir + "/" + name;
#endif
}

/// 目录里找可执行文件（Windows 依次试 原名 / .exe / .cmd / .bat；其余平台只用原名）。
bool findExeIn(const std::string& dir, const std::string& exeName, std::string* out) {
    if (dir.empty() || exeName.empty()) return false;
    std::error_code ec;
    const fs::path base = memoc::util::utf8Path(dir);
    if (!fs::exists(base, ec) || !fs::is_directory(base, ec)) return false;
    std::vector<std::string> names;
    names.push_back(exeName);
#ifdef _WIN32
    if (exeName.find('.') == std::string::npos) {
        names.push_back(exeName + ".exe");
        names.push_back(exeName + ".cmd");
        names.push_back(exeName + ".bat");
    }
#endif
    for (const auto& name : names) {
        const std::string full = nativePath(dir, name);
        if (fs::exists(memoc::util::utf8Path(full), ec)) {
            if (out) *out = full;
            return true;
        }
    }
    return false;
}

/// 读一个文本文件（UTF-8 路径安全）；读不到返回 false。
bool readTextFile(const std::string& path, std::string* out) {
    std::ifstream in(memoc::util::utf8Path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

/// 版本文件里的版本号（相对 exe 所在目录；命令不打印版本时靠它）。
std::string versionFromFile(const std::string& exePath, const LangDef& def) {
    if (def.systemVersionFile.empty() || def.systemVersionFileRegex.empty()) return std::string();
    const size_t pos = exePath.find_last_of("/\\");
    if (pos == std::string::npos) return std::string();
    const std::string dir = exePath.substr(0, pos);
    std::string text;
    if (!readTextFile(nativePath(dir, def.systemVersionFile), &text)) return std::string();
    return extractVersionText(text, def.systemVersionFileRegex);
}

}  // namespace

std::string extractVersionText(const std::string& text, const std::string& pattern) {
    if (text.empty()) return std::string();
    const std::string re = pattern.empty() ? std::string("([0-9]+(?:\\.[0-9]+)+)") : pattern;
    try {
        std::regex rx(re, std::regex::ECMAScript);
        std::smatch m;
        if (!std::regex_search(text, m, rx)) return std::string();
        if (m.size() > 1 && m[1].matched) return m[1].str();
        return m[0].str();
    } catch (const std::regex_error&) {
        return std::string();
    }
}

std::string nativeExePath(const std::string& dir, const std::string& name) {
    return nativePath(dir, name);
}

std::string probeExeOutput(const std::string& exePath, const std::vector<std::string>& args) {
    // 🔴 args 里**不能再带 exe 路径**：proc::Start 自己会给 exe 加引号拼命令行，
    //    再塞一遍就成了 `"exe" "exe" --version` ⇒ python 之类会当成多余参数直接报错。
    std::string cmd;
    for (const auto& a : args) {
        if (!cmd.empty()) cmd += " ";
        cmd += a;
    }
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = true;
    proc::Proc p = proc::StartU8(exePath, cmd, opt);
    if (p.pid == 0) return std::string();
    std::string out;
    std::string chunk;
    unsigned long code = 0;
    bool exited = false;
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(15)) {
        // 🔴 边跑边抽：管道写满时子进程会阻塞在 write 上，再等它退出就是死等。
        while (out.size() < 8192 && proc::ReadFrom(p, chunk, false, 0)) out += chunk;
        while (out.size() < 8192 && proc::ReadStderrFrom(p, chunk, false, 0)) out += chunk;
        if (proc::WaitExit(p, 0, &code)) { exited = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!exited) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        return out;
    }
    while (out.size() < 8192 && proc::ReadFrom(p, chunk, false, 0)) out += chunk;
    while (out.size() < 8192 && proc::ReadStderrFrom(p, chunk, false, 0)) out += chunk;
    proc::Close(p);
    return out;
}

std::vector<std::string> systemPathDirs(const std::string& storageRoot, const std::string& exeDir) {
    std::vector<std::string> out;
    const std::string path = envValueOf("PATH");
    const std::vector<std::string> managed = {
        storageRoot + "/shims", storageRoot + "/runtimes", exeDir + "/runtime"
    };
    std::string cur;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == kPathSep) {
            const std::string dir = normPath(cur);
            cur.clear();
            if (dir.empty()) continue;
            bool skip = false;
            for (const auto& root : managed) {
                if (underRoot(dir, root)) { skip = true; break; }
            }
            if (!skip) out.push_back(dir);
            continue;
        }
        cur.push_back(path[i]);
    }
    return out;
}

SystemEnv detectSystemEnv(const LangDef& def, const std::string& storageRoot, const std::string& exeDir) {
    SystemEnv out;
    const std::string exeName = !def.systemExe.empty() ? def.systemExe : fileNameOf(def.binRel);
    if (exeName.empty()) return out;
    out.exe = exeName;

    std::vector<std::string> dirs;
    for (const auto& varName : def.systemEnvVars) {
        const std::string value = envValueOf(varName.c_str());
        if (value.empty()) continue;
        dirs.push_back(normPath(value));
        dirs.push_back(normPath(value) + "/bin");
    }
    for (const auto& d : def.systemDirs) dirs.push_back(normPath(d));
    for (const auto& d : systemPathDirs(storageRoot, exeDir)) dirs.push_back(d);

    std::string exePath;
    std::vector<std::string> seen;
    for (const auto& dir : dirs) {
        if (std::find(seen.begin(), seen.end(), dir) != seen.end()) continue;
        seen.push_back(dir);
        if (findExeIn(dir, exeName, &exePath)) break;
    }
    if (exePath.empty()) return out;
    out.found = true;
    out.path = exePath;

    out.version = versionFromFile(exePath, def);
    if (!out.version.empty()) return out;
    std::vector<std::string> args = def.systemArgs;
    if (args.empty()) args.push_back("--version");
    out.version = extractVersionText(probeExeOutput(exePath, args), def.systemVersionRegex);
    return out;
}

}  // namespace midware::runtime
