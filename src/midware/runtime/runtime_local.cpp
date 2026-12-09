// runtime_local.cpp —— 本地多版本环境搜索的实现
#include "runtime_local.h"

#include "runtime_env.h"
#include "runtime_system.h"

#include "support/path_util.h"
#include "support/text_util.h"
#include "../../utils/process.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;

/// 目录归一（统一分隔符 + 去尾部）。
std::string normDir(const std::string& d) {
    std::string out = d;
    for (auto& c : out) {
        if (c == '\\') c = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

/// 展开 %VAR% 占位（只认 %NAME% 形态；未知变量原样保留）。
std::string expandVars(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '%') { out += s[i]; ++i; continue; }
        const size_t end = s.find('%', i + 1);
        if (end == std::string::npos || end == i + 1) { out += s[i]; ++i; continue; }
        const std::string name = s.substr(i + 1, end - i - 1);
        const std::string val = envValueOf(name.c_str());
        if (val.empty()) {
            out += s.substr(i, end - i + 1);
        } else {
            out += val;
        }
        i = end + 1;
    }
    return out;
}

/// 读文本文件（UTF-8 路径安全）。
bool readTextFile(const std::string& path, std::string* out) {
    std::ifstream in(memoc::util::utf8Path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

/// 目录是否存在。
bool dirExists(const std::string& d) {
    std::error_code ec;
    return fs::exists(memoc::util::utf8Path(d), ec) &&
           fs::is_directory(memoc::util::utf8Path(d), ec);
}

/// 列出目录下的子目录（跳过 . 开头的隐藏目录）。
std::vector<std::string> subDirsOf(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::exists(memoc::util::utf8Path(dir), ec)) return out;
    for (const auto& e : fs::directory_iterator(memoc::util::utf8Path(dir), ec)) {
        if (ec) break;
        if (!e.is_directory(ec)) continue;
        const std::string name = e.path().filename().string();
        if (!name.empty() && name[0] == '.') continue;
        out.push_back(normDir(e.path().string()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// 从候选根往下找第 depth 层的版本目录（depth=1 ⇒ 根下的直接子目录；depth=0 ⇒ 根自己）。
std::vector<std::string> versionDirsUnder(const std::string& root, int depth) {
    std::vector<std::string> out;
    if (depth <= 0) {
        out.push_back(root);
        return out;
    }
    std::vector<std::string> level = subDirsOf(root);
    for (int d = 1; d < depth && !level.empty(); ++d) {
        std::vector<std::string> next;
        for (const auto& dir : level) {
            for (const auto& sub : subDirsOf(dir)) next.push_back(sub);
        }
        level = next;
    }
    out = level;
    return out;
}

/// 目录存在才加进 PATH（不存在的目录塞进 PATH 只会让人以为装好了）。
std::string nativeDir(const std::string& d) {
#ifdef _WIN32
    std::string out = d;
    for (auto& c : out) {
        if (c == '/') c = '\\';
    }
    return out;
#else
    return d;
#endif
}

/// 在版本目录里找可执行文件（rel 相对版本目录）。
/// 先看 <版本目录>\rel；没有 ⇒ 看 <版本目录>\<子目录>\rel（Qt 的 kit 层：mingw73_64 / msvc2017_64）。
/// 返回**平台原生路径**（Windows 用反斜杠：前斜杠会让 cmd.exe 报「找不到指定的路径」）。
std::string findExeUnder(const std::string& dir, const std::string& rel) {
    const fs::path direct = memoc::util::utf8Path(dir) / memoc::util::utf8Path(rel);
    std::error_code ec;
    if (fs::exists(direct, ec)) return nativeDir(direct.string());
    const std::vector<std::string> subs = subDirsOf(dir);
    std::string picked;
    for (const auto& sub : subs) {
        const fs::path p = memoc::util::utf8Path(sub) / memoc::util::utf8Path(rel);
        if (!fs::exists(p, ec)) continue;
        const std::string name = fs::path(memoc::util::utf8Path(sub)).filename().string();
        if (name.find("x64") != std::string::npos) return nativeDir(p.string());
        if (picked.empty()) picked = nativeDir(p.string());
    }
    return picked;
}

}  // namespace

std::vector<std::string> expandRoots(const std::vector<std::string>& roots) {
    std::vector<std::string> out;
    for (const auto& raw : roots) {
        const std::string r = expandVars(raw);
        if (r.empty()) continue;
        const size_t star = r.find('*');
        if (star == std::string::npos) {
            if (dirExists(r)) out.push_back(normDir(r));
            continue;
        }
        // 通配根：取前缀目录，列出匹配项。
        const std::string prefix = r.substr(0, star);
        const size_t slash = prefix.find_last_of("/\\");
        const std::string parent = slash == std::string::npos ? std::string(".") : prefix.substr(0, slash);
        const std::string pat = slash == std::string::npos ? prefix : prefix.substr(slash + 1);
        std::error_code ec;
        if (!fs::exists(memoc::util::utf8Path(parent), ec)) continue;
        for (const auto& e : fs::directory_iterator(memoc::util::utf8Path(parent), ec)) {
            if (ec) break;
            if (!e.is_directory(ec)) continue;
            const std::string name = e.path().filename().string();
            if (pat.empty() || name.find(pat) != std::string::npos) {
                out.push_back(normDir(e.path().string()));
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::string dirOfRelExe(const std::string& exeRel) {
    const size_t slash = exeRel.find_last_of("/\\");
    if (slash == std::string::npos) return std::string();
    return exeRel.substr(0, slash);
}

std::string exeInDir(const std::string& dir, const LangDef& def) {
    std::error_code ec;
    if (!dirExists(dir)) return std::string();
    // local_exe_rel 优先（形如 bin\rustc.exe）；否则用 system_exe / bin_rel 拼。
    std::string rel = def.localExeRel;
    if (rel.empty()) {
        rel = def.binRel;
        if (rel.empty() && !def.systemExe.empty()) rel = def.systemExe;
    }
    if (rel.empty()) return std::string();
    const fs::path p = memoc::util::utf8Path(dir) / memoc::util::utf8Path(rel);
    if (fs::exists(p, ec)) return p.string();
    return findExeUnder(dir, rel);
}

std::string readExeVersion(const std::string& exePath, const LangDef& def) {
    if (exePath.empty()) return std::string();
    // 版本文件优先（java 的 <JAVA_HOME>/release 这类命令不打印版本的情况）。
    if (!def.systemVersionFile.empty() && !def.systemVersionFileRegex.empty()) {
        const fs::path p = memoc::util::utf8Path(exePath);
        const fs::path dir = p.parent_path();
        const fs::path vf = dir / memoc::util::utf8Path(def.systemVersionFile);
        std::string text;
        if (readTextFile(vf.string(), &text)) {
            const std::string v = extractVersionText(text, def.systemVersionFileRegex);
            if (!v.empty()) return v;
        }
    }
    // 否则跑一次命令抽版本号。
    std::vector<std::string> args = def.systemArgs;
    if (args.empty()) args.push_back("--version");
    return extractVersionText(probeExeOutput(exePath, args), def.systemVersionRegex);
}

std::vector<LocalEnv> scanFlavorEnvs(const FlavorDef& flavor, const LangDef& def,
                                      const std::string& exeDir) {
    std::vector<LocalEnv> out;
    std::vector<std::string> versionDirs;
    for (const auto& root : expandRoots(flavor.localRoots)) {
        for (const auto& dir : versionDirsUnder(root, flavor.localDepth)) {
            versionDirs.push_back(dir);
        }
    }
    for (const auto& varName : flavor.systemEnvVars) {
        const std::string v = envValueOf(varName.c_str());
        if (v.empty()) continue;
        const std::string dir = normDir(expandVars(v));
        if (dirExists(dir)) versionDirs.push_back(dir);
    }
    std::sort(versionDirs.begin(), versionDirs.end());
    versionDirs.erase(std::unique(versionDirs.begin(), versionDirs.end()), versionDirs.end());
    for (const auto& dir : versionDirs) {
        const std::string rel = flavor.localExeRel.empty() ? def.localExeRel : flavor.localExeRel;
        if (rel.empty()) continue;
        const std::string exe = findExeUnder(dir, rel);
        if (exe.empty()) continue;
        LocalEnv e;
        e.dir = dir;
        e.exePath = exe;
        e.flavor = flavor.name;
        e.version = flavor.versionFromDir
                        ? fs::path(memoc::util::utf8Path(dir)).filename().string()
                        : readExeVersion(e.exePath, def);
        if (e.version.empty()) continue;
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const LocalEnv& a, const LocalEnv& b) {
        if (a.version != b.version) return versionLess(b.version, a.version);
        return a.dir < b.dir;
    });
    return out;
}

std::vector<LocalEnv> scanLocalEnvs(const LangDef& def, const std::string& exeDir) {
    std::vector<LocalEnv> out;
    // 家族专属配置优先（各家族有自己的候选根与可执行文件路径）。
    for (const auto& flavor : def.flavors) {
        for (const auto& e : scanFlavorEnvs(flavor, def, exeDir)) out.push_back(e);
    }
    std::vector<std::string> directDirs;
    for (const auto& varName : def.systemEnvVars) {
        const std::string v = envValueOf(varName.c_str());
        if (v.empty()) continue;
        directDirs.push_back(normDir(expandVars(v)));
        directDirs.push_back(normDir(expandVars(v)) + "/bin");
    }
    for (const auto& d : def.systemDirs) directDirs.push_back(normDir(expandVars(d)));

    // 候选根下的第 local_depth 层 = 一个版本目录。
    std::vector<std::string> versionDirs;
    for (const auto& root : expandRoots(def.localRoots)) {
        for (const auto& dir : versionDirsUnder(root, def.localDepth)) versionDirs.push_back(dir);
    }
    // 直接指向的目录本身 = 一个版本（nvm 的 vX.Y.Z 就是这种形态）。
    for (const auto& d : directDirs) {
        if (dirExists(d)) versionDirs.push_back(d);
    }
    std::sort(versionDirs.begin(), versionDirs.end());
    versionDirs.erase(std::unique(versionDirs.begin(), versionDirs.end()), versionDirs.end());

    for (const auto& dir : versionDirs) {
        const std::string exe = exeInDir(dir, def);
        if (exe.empty()) continue;
        LocalEnv e;
        e.dir = dir;
        e.exePath = exe;
        e.flavor = def.localFlavor;
        e.version = def.localVersionFromDir
                        ? fs::path(memoc::util::utf8Path(dir)).filename().string()
                        : readExeVersion(exe, def);
        if (e.version.empty()) continue;
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const LocalEnv& a, const LocalEnv& b) {
        if (a.version != b.version) return versionLess(b.version, a.version);
        return a.dir < b.dir;
    });
    return out;
}

}  // namespace midware::runtime
