// runtime_types.h —— 语言与版本的数据结构（catalog 定义 / 版本条目 / 作用域枚举）
// 行为差异全部由 catalog（yaml）驱动，代码里不写死任何语言的地址与规则。
#pragma once

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace midware::runtime {

/// 作用域：全局 / 本项目（项目级覆盖全局）。
enum class Scope { Global, Project };

/// 激活态里的特殊值：用**系统已装的环境**（不写 shim、不把 memoc 目录前置到 PATH）。
inline constexpr const char* kSystemVersion = "system";

/// 环境来源：memoc 托管 / 本机已装（本地搜索扫到的）。
enum class EnvSource { Memoc, Local };

/// 系统里已装的该语言环境（探测结果）。
struct SystemEnv {
    bool found = false;    ///< 找到了可执行文件
    std::string version;   ///< 版本号（命令没打印版本时为空串）
    std::string path;      ///< 可执行文件绝对路径
    std::string exe;       ///< 命令名（如 node / java / rustc）
};

/// 一个已安装的环境（memoc 托管或本地已装）—— 环境登记表的���行。
struct EnvEntry {
    long long id = 0;          ///< 数字 ID（按目录唯一；同一目录反复扫复用同一个 ID）
    std::string lang;          ///< 语言 id
    std::string version;       ///< 版本号
    std::string dir;           ///< 环境目录（唯一性锚点）
    EnvSource source = EnvSource::Memoc;
    std::string flavor;        ///< 编译器家族（C++：msvc / mingw / clang；其它语言为空）
    std::string exePath;       ///< 可执行文件绝对路径（本地环境有值；memoc 托管的空）
};

/// 本地搜索到的环境（还没进登记表时的中间结果）。
struct LocalEnv {
    std::string version;   ///< 版本号
    std::string dir;       ///< 环境目录
    std::string exePath;   ///< 可执行文件绝对路径
    std::string flavor;    ///< 编译器家族
};

/// 列表用的一条本地已装环境（登记表项 + 可执行文件路径 + 是否当前激活）。
struct LocalEnvRow {
    long long id = 0;        ///< 环境数字 ID（环境登记表里唯一）
    std::string version;     ///< 版本号
    std::string dir;         ///< 环境目录
    std::string exePath;     ///< 可执行文件绝对路径
    std::string flavor;      ///< 编译器家族
    bool current = false;    ///< 当前激活的就是它
};

/// 一个编译器家族（C++：msvc / mingw / clang）的专属扫描配置。
struct FlavorDef {
    std::string name;                    ///< 家族名
    std::vector<std::string> localRoots;  ///< 该家族的候选根目录（通配前缀）
    std::string localExeRel;              ///< 相对版本目录的可执行文件路径
    int localDepth = 1;                   ///< 候选根下第几层是版本目录
    bool versionFromDir = false;          ///< 版本号直接取版本目录名
    std::vector<std::string> systemEnvVars; ///< 该家族用到的环境变量名
};

/// 一门语言的一个版本源（原址 / 国内镜像）。语言设置决定用哪个源的资产与下载地址。
struct VersionSource {
    std::string id;          ///< 源标识（cn = 国内镜像；origin = 原址；自定义也可）
    std::string url;         ///< 版本列表地址
    std::string format;      ///< 版本列表格式（空 = 沿用语言级 versions_format）
    std::string assetMirror; ///< 资产地址模板（空 = 沿用语言级 asset_url_mirror）
    std::vector<std::string> mirrorUrls;  ///< 候选下载源（空 = 沿用语言级 mirror_urls）
    std::vector<std::pair<std::string, std::string>> downloadHeaders;  ///< 额外请求头
};

/// 一次刷新用的「有效源」：语言级默认值 + 版本源覆盖（地址 / 格式 / 资产镜像）。
struct EffSource {
    std::string id;           ///< 源标识（origin = 语言级原址；其余取自 version_sources 的键）
    std::string url;          ///< 版本列表地址
    std::string format;       ///< 版本列表格式
    std::string assetMirror;  ///< 资产地址模板（{tag}/{name}/{asset_id} 占位）
    /// 资产请求头（名 → 值）；GitHub 资产端点要 Accept: application/octet-stream。
    std::vector<std::pair<std::string, std::string>> downloadHeaders;
};

/// catalog 里的一条版本种子（离线可见的版本，不需要联网就能列出来）。
struct SeedVersion {
    std::string version;
    std::string url;
    long long size = 0;
    std::string build;   ///< 附加构建号（adoptium 的 jdk-25.0.5+8 ⇒ build = "8"）
    std::string tag;     ///< 源站的 release tag（github_release 用；镜像地址要它）
    long long assetId = 0;  ///< 源站资产 id（github_release 用；资产 API 端点要它）
};

/// 一次取源的结果：命中的版本 + 失败原因（code 机器可读 / message 可读）。
struct SourceFetch {
    std::vector<SeedVersion> versions;
    std::string code;     ///< 失败原因码（空 = 成功）
    std::string message;  ///< 失败原因（中文可读；给界面兜底）
};

/// 一条刷新失败记录（哪门语言 + 原因码 + 可读原因）。
struct JobFailure {
    std::string lang;     ///< 语言 id
    std::string code;     ///< 原因码（前端可按它本地化；空 = 用 message）
    std::string message;  ///< 可读原因（后端中文兜底）
};

/// 一条语言定义（来自 runtime_catalog.yaml）。
struct LangDef {
    std::string id;              ///< 机器标识（node / python / go / bash）
    std::string name;            ///< 界面显示名
    int order = 0;               ///< 排序（小的在前）
    bool defaultEnabled = false; ///< 默认出现在列表里（用户可再加别的）
    bool builtinSeed = false;    ///< 是否有 vendor 内置种子
    std::string versionsUrl;     ///< 版本列表源
    std::string versionsFormat;  ///< json_array / html_links / none
    std::string versionField;    ///< json_array 模式的版本字段名
    std::string versionPattern;  ///< html_links 模式的版本正则
    std::string versionPrefix;   ///< 版本号前缀（如 go 的 "go"）；显示时剥掉，拼 URL 时保留
    int limit = 30;              ///< 最多取多少个版本
    std::string archiveUrl;      ///< 下载地址模板（{ver} 占位）
    std::string archiveName;     ///< 下载文件名模板（{ver} 占位）
    std::string installKind;     ///< zip / exe / none
    std::string silentArgs;      ///< exe 静默安装参数模板（{dir} 占位）
    std::string installLayout;   ///< 落地口径：flat（剥顶层）/ merge（合并组件）/ promote（提升子目录）
    std::string installSubpath;  ///< promote 用的子目录模板（{num}/{ver}/{nodots} 占位）
    std::string assetPattern;    ///< 资产名匹配正则（github_release / html_packages 用）
    std::string assetUrlMirror;  ///< 资产镜像地址模板（{tag}=release tag，{name}=资产文件名）
    std::vector<std::string> mirrorUrls;  ///< 候选源地址模板（{ver}/{num}/{build} 占位）；公共镜像
    std::vector<std::string> mirrorBases; ///< 候选源基址（基址 + 原地址的路径部分）；公共镜像
    /// 下载时额外带的请求头（名 → 值）；如 GitHub 资产端点要 Accept: application/octet-stream。
    std::vector<std::pair<std::string, std::string>> downloadHeaders;
    std::string versionDirPattern;   ///< 版本目录名正则（html_packages 用；捕获组 = 版本 id）
    std::string kitDirPattern;    ///< 工具链目录名正则（html_packages 用；版本目录与包目录之间那层）
    std::string packageDirPattern; ///< 包目录名正则（html_packages 用；资产文件所在目录）
    std::string binRel;          ///< 运行时可执行文件相对路径（写 shim 用）
    std::vector<std::string> binDirs;   ///< 进 PATH 的子目录（相对运行时目录）
    std::vector<std::string> aliases;   ///< 额外命令名（各写一个 shim）
    std::string checksumUrl;     ///< 校验和来源模板（{ver}/{num} 占位）；空 = 不校验
    std::vector<VersionSource> versionSources;  ///< 备用版本源（国内镜像等）；语言设置决定优先级
    std::vector<SeedVersion> seedVersions;
    std::string systemExe;         ///< 系统环境探测用的命令名（缺省 = bin_rel 的文件名）
    std::vector<std::string> systemArgs;    ///< 探测版本用的参数（缺省 = --version）
    std::string systemVersionRegex; ///< 从探测输出抽版本号的正则（缺省 = 取第一个 x.y.z）
    std::vector<std::string> systemDirs;    ///< 额外的候选目录（绝对路径）
    std::vector<std::string> systemEnvVars; ///< 环境变量名（其值与 value/bin 作为候选目录）
    std::string systemVersionFile;  ///< 相对 exe 目录的版本文件（命令不打印版本时用）
    std::string systemVersionFileRegex; ///< 从版本文件抽版本号的正则
    std::vector<std::string> localRoots;  ///< 本地多版本搜索的候选根目录（通配前缀）
    std::string localExeRel;             ///< 本地扫描的可执行文件相对路径（如 bin\\rustc.exe）
    int localDepth = 1;                   ///< 候选根下第几层是版本目录（默认 1）
    std::string localFlavor;             ///< 编译器家族（C++：msvc / mingw / clang）
    bool localVersionFromDir = false;    ///< 版本号直接取版本目录名（不跑可执行文件）
    std::vector<FlavorDef> flavors;      ///< 家族专属扫描配置（C++ 用）
    std::vector<std::string> envVars;    ///< 环境包：附加环境变量（值 = 相对目录或绝对路径）
};

/// 列表用的一条版本（catalog + 本地缓存 + 磁盘实况合并后的结果）。
struct VersionRow {
    std::string version;
    std::string tag;       ///< runtime:<lang>:<version>（下载任务标签）
    std::string url;
    long long size = 0;
    bool installed = false;  ///< 已装（磁盘实况）
    bool builtin = false;    ///< 内置种子（不可删）
    bool current = false;    ///< 当前作用域下正在用的版本
    std::string dir;         ///< 已安装目录
    std::string installState;///< 空 / downloading / installing / failed
    std::string installError;///< 安装失败原因
    int installPercent = 0;  ///< 安装进度百分比（0-100；下载阶段由下载管理器给）
};

/// 列表用的一条语言。
struct LangRow {
    std::string id;
    std::string name;
    std::string current;          ///< 当前版本号（未装为空；= system 表示用系统环境）
    long long currentEnvId = 0;   ///< 当前激活环境在登记表里的数字 ID（0 = 无 / system）
    std::string currentEnvSource; ///< 当前激活环境的来源（memoc / local / system）
    std::vector<VersionRow> versions;
    SystemEnv system;             ///< 系统里已装的该语言环境（探测结果）
    bool versionSource = false;   ///< catalog 里配了官方版本源（没有 ⇒ 不能刷新版本列表）
    std::vector<LocalEnvRow> localEnvs; ///< 本地已装的环境（搜索本地后有值）
};

/// 一条安装过程的状态（安装中 / 失败原因）。
struct InstallState {
    std::string state;  ///< 空 / installing / failed
    std::string error;  ///< 失败原因（failed 时有值）
};

/// 语言与版本的完整快照（runtime_list 的返回体）。
struct Snapshot {
    std::string scope;
    std::vector<LangRow> languages;
    std::vector<LangDef> available;  ///< catalog 里尚未添加的语言
};

/// 模板占位替换：{ver} 换成原始版本号（node 的 "v26.12.1"），{num} 换成显示版本号（"26.12.1"）。
/// {build} 换成附加构建号（adoptium 的 "8"；没有 ⇒ 空串）；{nodots} = 显示版本去掉点号。
inline std::string substTemplate(const std::string& tpl, const std::string& raw, const std::string& num,
                                 const std::string& build = "") {
    std::string out = tpl;
    const size_t vpos = out.find("{ver}");
    if (vpos != std::string::npos) out.replace(vpos, 5, raw);
    const size_t npos = out.find("{num}");
    if (npos != std::string::npos) out.replace(npos, 5, num);
    const size_t bpos = out.find("{build}");
    if (bpos != std::string::npos) out.replace(bpos, 7, build);
    const size_t dpos = out.find("{nodots}");
    if (dpos != std::string::npos) {
        std::string nodots;
        for (const char c : num) {
            if (c != '.') nodots += c;
        }
        out.replace(dpos, 8, nodots);
    }
    return out;
}

/// 剥掉版本号前缀（go 的 "go1.21.0" ⇒ "1.21.0"；llvm 的 "llvmorg-20.1.0" ⇒ "20.1.0"）。
inline std::string stripVersionPrefix(const std::string& raw, const std::string& prefix) {
    if (!prefix.empty() && raw.rfind(prefix, 0) == 0) return raw.substr(prefix.size());
    return raw;
}

/// 版本号 → 可比较的数字段（"3.13.14" → {3,13,14}）。
inline std::vector<long long> versionParts(const std::string& v) {
    std::vector<long long> out;
    size_t i = 0;
    while (i < v.size()) {
        if (v[i] < '0' || v[i] > '9') break;
        long long n = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') {
            n = n * 10 + (v[i] - '0');
            i += 1;
        }
        out.push_back(n);
        if (i < v.size() && v[i] == '.') i += 1;
        else break;
    }
    return out;
}

/// 版本号比较：a < b ⇒ true（按数字段逐段比，缺段当 0）。
inline bool versionLess(const std::string& a, const std::string& b) {
    const auto pa = versionParts(a);
    const auto pb = versionParts(b);
    for (size_t i = 0; i < std::max(pa.size(), pb.size()); i += 1) {
        const long long x = i < pa.size() ? pa[i] : 0;
        const long long y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x < y;
    }
    return false;
}

/// 字节数 → 人类可读（1024 进制；B 不带小数，其余一位小数；非正数返回空串）。
inline std::string formatBytes(long long n) {
    if (n <= 0) return std::string();
    static const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(n);
    int i = 0;
    while (v >= 1024.0 && i < 4) {
        v /= 1024.0;
        i += 1;
    }
    char buf[32];
    if (i == 0) {
        std::snprintf(buf, sizeof(buf), "%lld B", n);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f %s", v, kUnits[i]);
    }
    return std::string(buf);
}

}  // namespace midware::runtime
