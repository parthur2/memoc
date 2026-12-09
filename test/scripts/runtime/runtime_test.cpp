// runtime_test.cpp —— 语言与版本管理自测（catalog 解析 / 激活态 / 版本合并 / 启用删除清理 / 解压落盘 / 安装入队）
// 自带临时目录与假 catalog；不依赖外网（安装只验证「入队到下载管理器 + tag 正确」，地址指向 127.0.0.1）。
#include "../../../src/midware/runtime/runtime_catalog.h"
#include "../../../src/midware/runtime/runtime_envs.h"
#include "../../../src/midware/runtime/runtime_extract.h"
#include "../../../src/midware/runtime/runtime_manager.h"
#include "../../../src/midware/runtime/runtime_store.h"
#include "../../../src/midware/_util/midware_download.h"
#include "../../../src/utils/download/manager/dl_manager.h"
#include "../../../src/utils/process.h"
#include "../../../src/utils/support/path_util.h"
#include "../../../src/utils/support/text_util.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using midware::runtime::LangDef;
using midware::runtime::Scope;
using midware::runtime::Snapshot;

/// 跑环境登记表相关的场景（实现在 runtime_env_test.cpp，共享下面的断言计数）。
void runEnvScenarios(midware::runtime::RuntimeManager& mgr, const std::string& storage,
                     const std::string& exeDir, const std::string& localRoot,
                     const std::string& realCatalogDir);

/// 跑安装 / 卸载相关的场景（实现在 runtime_install_test.cpp）。
void runLayoutScenarios(const std::string& tmp);
void runInstallScenarios(midware::runtime::RuntimeManager& mgr, const std::string& tmp,
                         const std::string& exeDir);
void runCleanupScenarios(midware::runtime::RuntimeManager& mgr, const std::string& storage);
void runRedirectScenario(midware::runtime::RuntimeManager& mgr, const std::string& tmp,
                         const std::string& exeDir);
/// 卡流（服务端只回响应头不发正文）与连接超时的场景。
void runStallScenario(const std::string& tmp);
void runConnectTimeoutScenario();
void runConnectHangScenario();
/// 后台任务与异步刷新的场景（实现见 runtime_jobs_test.cpp）。
void runJobScenarios(midware::runtime::RuntimeManager& mgr, const std::string& exeDir);
/// 安装事件 / 体积文案 / 版本行安装字段的场景（实现见 runtime_events_test.cpp）。
void runEventScenarios(midware::runtime::RuntimeManager& mgr);
/// 多版本源（语言 → 源优先级 / 合并去重 / 限流原因码）的场景（实现见 runtime_sources_test.cpp）。
void runSourceScenarios();

namespace memoc_test {
int g_pass = 0;
int g_fail = 0;
}  // namespace memoc_test

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;

void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

void checkStr(const std::string& got, const std::string& want, const std::string& name) {
    check(got == want, name + "（期望 " + want + "，实际 " + got + "）");
}

/// 写一个文本文件（UTF-8 路径安全）。
void writeFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(memoc::util::utf8Path(path), std::ios::binary | std::ios::trunc);
    out << text;
}

/// 找系统自带的 tar.exe（CreateProcess 不搜 PATH ⇒ 必须给全路径）。
std::string findTarExe() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {0};
    const DWORD n = GetEnvironmentVariableW(L"SystemRoot", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return memoc::util::wideToUtf8(buf) + "/System32/tar.exe";
    }
#endif
    return "tar";
}

/// 跑一个子进程等它退出；返回退出码。
int runTool(const std::string& exe, const std::string& args) {
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = false;
    proc::Proc p = proc::Start(memoc::util::utf8ToWide(exe), memoc::util::utf8ToWide(args), opt);
    if (p.pid == 0) return -1;
    unsigned long code = 0;
    if (!proc::WaitExit(p, 60000, &code)) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        return -1;
    }
    proc::Close(p);
    return static_cast<int>(code);
}

/// 跑一个子进程等它退出并抓输出；返回退出码（-1 = 起不来或超时）。
int runToolCapture(const std::string& exe, const std::string& args, std::string* out) {
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = true;
    proc::Proc p = proc::Start(memoc::util::utf8ToWide(exe), memoc::util::utf8ToWide(args), opt);
    if (p.pid == 0) return -1;
    std::string chunk;
    proc::ReadFrom(p, chunk, true, 3000);
    if (out) out->append(chunk);
    unsigned long code = 0;
    if (!proc::WaitExit(p, 10000, &code)) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        return -1;
    }
    proc::ReadFrom(p, chunk, false, 0);
    if (out) out->append(chunk);
    proc::Close(p);
    return static_cast<int>(code);
}

/// 读本进程的环境变量（两段式取长度 ⇒ 长值不会被截断）。
std::string parentEnv(const char* key) {
#ifdef _WIN32
    const std::wstring wkey = memoc::util::utf8ToWide(key);
    const DWORD need = GetEnvironmentVariableW(wkey.c_str(), nullptr, 0);
    if (need == 0) return std::string();
    std::wstring buf(static_cast<size_t>(need), L'\0');
    const DWORD n = GetEnvironmentVariableW(wkey.c_str(), &buf[0], need);
    if (n == 0 || n >= need) return std::string();
    buf.resize(static_cast<size_t>(n));
    return memoc::util::wideToUtf8(buf);
#else
    const char* v = std::getenv(key);
    return (v && *v) ? std::string(v) : std::string();
#endif
}

/// 写本进程的环境变量（测试后要还原）。
void setParentEnv(const char* key, const std::string& value) {
#ifdef _WIN32
    SetEnvironmentVariableW(memoc::util::utf8ToWide(key).c_str(),
                            value.empty() ? nullptr : memoc::util::utf8ToWide(value).c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}

/// 去掉首尾空白（cmd 回显带 CRLF）。
std::string trimText(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return std::string();
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

/// 测试 catalog 的 node 段（版本源指向 127.0.0.1，安装不会真去外网）。
std::string catNode() {
    return
        "  node:\n"
        "    name: Node\n"
        "    order: 10\n"
        "    default_enabled: true\n"
        "    builtin_seed: true\n"
        "    versions_url: http://127.0.0.1:1/index.json\n"
        "    versions_format: json_array\n"
        "    version_field: version\n"
        "    version_prefix: v\n"
        "    limit: 30\n"
        "    archive_url: http://127.0.0.1:1/v{num}/{ver}.zip\n"
        "    archive_name: node-{ver}-win-x64.zip\n"
        "    install_kind: zip\n"
        "    bin_rel: node.exe\n"
        "    bin_dirs:\n"
        "      - .\n"
        "    aliases:\n"
        "      - npm\n"
        "    seed_versions:\n"
        "      \"26.12.1\":\n"
        "        url: http://127.0.0.1:1/v26.12.1/v26.12.1.zip\n"
        "        size: 41901456\n";
}

/// 测试 catalog 的 python 段（只装不下载，所以 install_kind=none）。
std::string catPython() {
    return
        "  python:\n"
        "    name: Python\n"
        "    order: 20\n"
        "    default_enabled: true\n"
        "    install_kind: none\n"
        "    bin_rel: python.exe\n"
        "    bin_dirs:\n"
        "      - .\n"
        "    aliases:\n"
        "      - python3\n";
}

/// 测试 catalog 的 go 段（默认不列出，可被「添加语言」加进来）。
std::string catGo() {
    return
        "  go:\n"
        "    name: Go\n"
        "    order: 30\n"
        "    default_enabled: false\n"
        "    install_kind: zip\n";
}

/// 测试 catalog 的 sysprobe 段（用 cmd /c echo 探测系统版本号）。
std::string catSysProbe() {
    return
        "  sysprobe:\n"
        "    name: SysProbe\n"
        "    order: 50\n"
        "    default_enabled: true\n"
        "    install_kind: none\n"
        "    bin_rel: probe.exe\n"
        "    bin_dirs:\n"
        "      - .\n"
        "    system_exe: cmd\n"
        "    system_args:\n"
        "      - /c\n"
        "      - echo\n"
        "      - 1.2.3\n"
        "    system_version_regex: ([0-9]+[.][0-9]+[.][0-9]+)\n";
}

/// 测试 catalog 的 nosuch 段（探测一个根本不存在的命令）。
std::string catNoSuch() {
    return
        "  nosuch:\n"
        "    name: NoSuch\n"
        "    order: 60\n"
        "    default_enabled: false\n"
        "    install_kind: none\n"
        "    system_exe: definitely_not_a_real_command_xyz\n";
}

/// 测试 catalog 的 localscan 段（本地多版本扫描：候选根指向临时目录）。
std::string catLocalScan(const std::string& root) {
    return
        "  localscan:\n"
        "    name: LocalScan\n"
        "    order: 70\n"
        "    default_enabled: true\n"
        "    install_kind: none\n"
        "    bin_rel: node.exe\n"
        "    bin_dirs:\n"
        "      - .\n"
        "    local_roots:\n"
        "      - \"" + root + "\"\n"
        "    local_depth: 1\n"
        "    local_exe_rel: node.exe\n"
        "    system_version_file: version.txt\n"
        "    system_version_file_regex: 'v([0-9]+[.][0-9]+[.][0-9]+)'\n"
        "    env_vars:\n"
        "      - LOCALSCRAN_HOME=.\n";
}

/// 测试 catalog 的 cppfam 段（C++ 家族：每个家族有自己的根 / 深度 / 版本号来源）。
std::string catCppFam() {
    return
        "  cppfam:\n"
        "    name: CppFam\n"
        "    order: 80\n"
        "    default_enabled: false\n"
        "    install_kind: none\n"
        "    flavors:\n"
        "      msvc:\n"
        "        local_roots:\n"
        "          - \"C:\\VS\\MSVC\"\n"
        "        local_depth: 1\n"
        "        local_exe_rel: bin\\cl.exe\n"
        "        version_from_dir: true\n"
        "      mingw:\n"
        "        local_roots:\n"
        "          - \"C:\\mingw\"\n"
        "        local_depth: 2\n"
        "        local_exe_rel: bin\\g++.exe\n";
}

/// 测试用的 catalog 全文。
std::string testCatalog(const std::string& localRoot) {
    return std::string("languages:\n") + catNode() + catPython() + catGo() + catSysProbe() +
           catNoSuch() + catLocalScan(localRoot) + catCppFam();
}

/// 找一门语言；找不到返回 nullptr。
const midware::runtime::LangRow* findLang(const Snapshot& s, const std::string& id) {
    for (const auto& l : s.languages) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

/// 找一条版本；找不到返回 nullptr。
const midware::runtime::VersionRow* findVer(const midware::runtime::LangRow& l, const std::string& v) {
    for (const auto& x : l.versions) {
        if (x.version == v) return &x;
    }
    return nullptr;
}

/// 场景 1：catalog 解析（字段 / 前缀 / 种子 / 排序）。
void scenarioCatalog(const std::string& exeDir) {
    midware::runtime::Catalog::instance().load(exeDir, nullptr);
    const auto& langs = midware::runtime::Catalog::instance().langs();
    check(langs.size() == 7, "catalog 解析出 7 门语言");
    if (langs.size() < 3) return;
    checkStr(langs[0].id, "node", "catalog 按 order 排序，第一门是 node");
    const LangDef* node = midware::runtime::Catalog::instance().find("node");
    check(node != nullptr, "catalog 能按 id 找到 node");
    if (!node) return;
    checkStr(node->name, "Node", "catalog 读到语言名");
    checkStr(node->versionPrefix, "v", "catalog 读到版本号前缀");
    checkStr(node->versionField, "version", "catalog 读到 json 版本字段名");
    checkStr(node->installKind, "zip", "catalog 读到安装方式");
    checkStr(node->binRel, "node.exe", "catalog 读到可执行文件相对路径");
    check(node->binDirs.size() == 1 && node->binDirs[0] == ".", "catalog 读到 PATH 子目录列表");
    check(node->aliases.size() == 1 && node->aliases[0] == "npm", "catalog 读到命令别名列表");
    check(node->seedVersions.size() == 1, "catalog 读到 1 条版本种子");
    if (!node->seedVersions.empty()) {
        checkStr(node->seedVersions[0].version, "26.12.1", "版本种子号正确");
        check(node->seedVersions[0].size == 41901456, "版本种子体积正确");
    }
    const LangDef* go = midware::runtime::Catalog::instance().find("go");
    check(go != nullptr && !go->defaultEnabled, "catalog 里 go 默认不列出");
}

/// 场景 2：版本合并（种子 + 已装 + 内置 + 当前 + 体积 + tag）。
void scenarioVersions(midware::runtime::RuntimeManager& mgr, const std::string& storage,
                      const std::string& exeDir) {
    writeFile(exeDir + "/runtime/node/26.12.1/node.exe", "builtin-binary");
    writeFile(storage + "/runtimes/node/20.1.0/node.exe", "user-binary");
    writeFile(storage + "/runtimes/node/20.1.0/.size", "1234");
    std::string err;
    const Snapshot snap = mgr.list(Scope::Global, std::string(), &err);
    check(err.empty(), "runtime_list 不报错");
    const midware::runtime::LangRow* node = findLang(snap, "node");
    check(node != nullptr, "列表里有 node");
    if (!node) return;
    check(node->versions.size() == 2, "node 下有 2 个版本（种子 + 已装）");
    const midware::runtime::VersionRow* seed = findVer(*node, "26.12.1");
    check(seed != nullptr, "能找到种子版本 26.12.1");
    if (seed) {
        check(seed->builtin, "内置目录里的版本标 builtin");
        check(seed->installed, "内置目录里的版本算已安装");
        checkStr(seed->tag, "runtime:node:26.12.1", "版本行的下载 tag 正确");
    }
    const midware::runtime::VersionRow* user = findVer(*node, "20.1.0");
    check(user != nullptr, "能找到用户安装版本 20.1.0");
    if (user) {
        check(user->installed && !user->builtin, "用户安装的版本不是 builtin");
        check(user->size == 1234, "用户安装版本读到 .size 体积");
    }
    check(findLang(snap, "go") == nullptr, "默认没添加的 go 不出现在列表里");
    check(snap.available.size() == 3, "available 里列出 3 门可添加的语言");    if (!snap.available.empty()) checkStr(snap.available[0].id, "go", "可添加的第一个是 go");
}

/// 场景 3：启用 / 删除 / 清理（激活态 + shim + 保护规则）。
void scenarioActions(midware::runtime::RuntimeManager& mgr, const std::string& storage) {
    std::string err;
    const std::string proj = storage + "/proj";
    check(mgr.activate("node", "20.1.0", Scope::Global, std::string(), &err), "启用 20.1.0 成功");
    check(err.empty(), "启用不报错");
    check(fs::exists(memoc::util::utf8Path(storage + "/shims/node.cmd")), "启用后写出 shim");
    check(mgr.activate("node", "20.1.0", Scope::Project, proj, &err), "项目作用域启用成功");
    check(fs::exists(memoc::util::utf8Path(proj + "/.memoc/runtime.json")), "项目作用域写出激活态文件");
    const Snapshot g = mgr.list(Scope::Global, std::string(), &err);
    const Snapshot p = mgr.list(Scope::Project, proj, &err);
    const auto* gnode = findLang(g, "node");
    const auto* pnode = findLang(p, "node");
    checkStr(gnode ? gnode->current : "", "20.1.0", "全局作用域当前版本正确");
    checkStr(pnode ? pnode->current : "", "20.1.0", "项目作用域读到自己的当前版本");
    check(!mgr.remove("node", "20.1.0", &err), "当前版本不可删除");
    check(!err.empty(), "删除当前版本给出原因");
    check(!mgr.remove("node", "26.12.1", &err), "内置版本不可删除");
    writeFile(storage + "/runtimes/node/18.0.0/node.exe", "old-binary");
    int removed = 0;
    check(mgr.cleanup(&removed, &err), "清理未使用执行成功");
    check(removed == 1, "清理掉 1 个非激活版本");
    check(!fs::exists(memoc::util::utf8Path(storage + "/runtimes/node/18.0.0")), "非激活版本目录被删");
    check(fs::exists(memoc::util::utf8Path(storage + "/runtimes/node/20.1.0")), "当前版本未被清理");
}

/// 场景 4：解压落盘（造带顶层目录的 zip ⇒ 解压后顶层目录被剥掉）。
void scenarioExtract(const std::string& tmp) {
    const std::string src = tmp + "/zsrc";
    const std::string inner = src + "/node-v1.2.3-win-x64";
    writeFile(inner + "/node.exe", "binary");
    writeFile(inner + "/lib.txt", "lib");
    const std::string zip = tmp + "/a.zip";
    const int mk = runTool(findTarExe(), "-a -c -f \"" + zip + "\" -C \"" + src + "\" node-v1.2.3-win-x64");
    check(mk == 0, "tar.exe 造 zip 成功");
    const std::string dest = tmp + "/zout";
    std::string err;
    check(midware::runtime::extractArchive(zip, dest, &err), "解压 zip 成功");
    if (!err.empty()) std::printf("       解压错误：%s\n", err.c_str());
    check(fs::exists(memoc::util::utf8Path(dest + "/node.exe")), "解压后顶层目录被剥掉（文件在根下）");
    check(!fs::exists(memoc::util::utf8Path(dest + "/node-v1.2.3-win-x64")), "顶层目录本身已移除");
}

/// 场景 5：安装走下载管理器（tag 与下载地址正确，任务真进队列）。
void scenarioInstall(midware::runtime::RuntimeManager& mgr) {
    std::string tag;
    long long id = 0;
    std::string err;
    const bool ok = mgr.install("node", "22.5.0", &tag, &id, &err);
    check(ok, "安装请求入队成功");
    if (!ok) {
        std::printf("       错误：%s\n", err.c_str());
        return;
    }
    checkStr(tag, "runtime:node:22.5.0", "安装任务的 tag 形如 runtime:<lang>:<version>");
    check(id > 0, "安装返回了下载任务 id");
    std::string lerr;
    const auto rows = midware::downloadManager().list("", &lerr);
    bool found = false;
    for (const auto& r : rows) {
        if (r.tag == "runtime:node:22.5.0") found = true;
    }
    check(found, "安装任务确实进了全局下载管理器的队列");
    check(!mgr.install("node", "20.1.0", &tag, &id, &err), "已安装的版本不能再发起安装");
}

/// 场景 6：内置种子自动激活（开箱即用）+ shim 写出。
void scenarioAutoActivate(midware::runtime::RuntimeManager& mgr, const std::string& exeDir) {
    writeFile(exeDir + "/runtime/python/3.13.14/python.exe", "builtin-python");
    mgr.autoActivateBuiltins();
    const std::string py = mgr.activeBin("python");
    check(!py.empty(), "内置种子被自动激活（activeBin 有值）");
    check(py.find("3.13.14") != std::string::npos, "自动激活的是内置版本 3.13.14");
    check(fs::exists(memoc::util::utf8Path(exeDir + "/runtime/python/3.13.14/python.exe")),
          "内置目录存在");
}

/// 场景 7：子进程环境注入（memoc 段前置；系统 PATH 原样保留在后）。
void scenarioEnvInjection(midware::runtime::RuntimeManager& mgr, const std::string& storage) {
    std::string raw;
    const int rc = runToolCapture("cmd.exe", "/c echo %PATH%", &raw);
    const std::string path = trimText(raw);
    check(rc == 0, "子进程能起来并回显 PATH");
    check(path.find("shims") != std::string::npos, "注入的 PATH 含 shims 目录");
    check(path.find("3.13.14") != std::string::npos, "注入的 PATH 含激活版本的 bin 目录");
    check(path.find(".local/bin") != std::string::npos || path.find(".local\\bin") != std::string::npos,
          "注入的 PATH 含 ~/.local/bin（skillhub wrapper 落点）");
    std::map<std::string, std::string> env;
    mgr.applyEnv(&env);
    checkStr(env["SKILLHUB_CALLER"], "memoc", "子进程环境带 SKILLHUB_CALLER=memoc");
    checkStr(env["MEMOC_SKILLS_DIR"], storage + "/skills", "子进程环境带技能目录");
    const std::string prefix = env[proc::kEnvPathPrepend];
    check(prefix.find("shims") != std::string::npos, "applyEnv 交出的 PATH 前置段含 shims");
    check(prefix.find(".skillhub") != std::string::npos, "applyEnv 交出的 PATH 前置段含 ~/.skillhub");
    check(env.find("PATH") == env.end(), "applyEnv 不直接写 PATH（由 proc 层与父进程 PATH 合并）");
}

/// 场景 8：子进程 PATH 必须 ⊇ 父进程 PATH（runtime 注入只做加法，不做替换）。
void scenarioPathInvariant() {
    const std::string sys = parentEnv("PATH");
    std::string raw;
    runToolCapture("cmd.exe", "/c echo %PATH%", &raw);
    const std::string path = trimText(raw);
    check(!sys.empty() && path.find(sys) != std::string::npos,
          "子进程 PATH 含父进程完整 PATH（不被替换）");
    check(!sys.empty() && path.size() > sys.size() &&
              path.compare(path.size() - sys.size(), sys.size(), sys) == 0,
          "子进程 PATH 以父进程 PATH 结尾（memoc 段前置）");
#ifdef _WIN32
    check(path.find("System32") != std::string::npos, "子进程 PATH 含 System32（cmd 外部命令可用）");
#endif
}

/// 场景 9：cmd 里的外部命令可用（findstr / where powershell 都要通）。
void scenarioShellCommands() {
#ifdef _WIN32
    std::string out;
    const int rc = runToolCapture("cmd.exe", "/d /c \"echo hello | findstr /i hello\"", &out);
    check(rc == 0, "cmd 里 findstr 管道可用（exit=0）");
    check(out.find("hello") != std::string::npos, "findstr 管道有正常输出");
    std::string wh;
    const int rc2 = runToolCapture("cmd.exe", "/d /c \"where powershell\"", &wh);
    check(rc2 == 0, "cmd 里 where powershell 可用");
    check(wh.find("powershell") != std::string::npos, "where powershell 能查到 powershell");
#endif
}

/// 场景 10：父进程 PATH 超过 1024 字符时不被截断。
void scenarioLongPath() {
    const std::string orig = parentEnv("PATH");
    std::string marker = "C:/memoc_long_path_marker";
    while (marker.size() < 1200) marker += "_x";
    setParentEnv("PATH", orig + ";" + marker);
    std::string raw;
    runToolCapture("cmd.exe", "/c echo %PATH%", &raw);
    const std::string path = trimText(raw);
    setParentEnv("PATH", orig);
    check(path.size() > 1024, "超长 PATH 场景确实超过 1024 字符");
    check(path.find(marker) != std::string::npos, "超长父 PATH 完整传给子进程（不截断）");
}

/// 场景 11：系统语言环境探测（找可执行文件 + 跑一次抽版本号）。
void scenarioSystemEnv(midware::runtime::RuntimeManager& mgr) {
    std::string err;
    const Snapshot snap = mgr.list(Scope::Global, std::string(), &err);
    const midware::runtime::LangRow* probe = findLang(snap, "sysprobe");
    check(probe != nullptr, "列表里有 sysprobe");
    if (!probe) return;
    check(probe->system.found, "系统里探测到 sysprobe 的可执行文件");
    checkStr(probe->system.version, "1.2.3", "从探测输出抽到版本号");
    check(!probe->system.path.empty(), "探测结果带可执行文件路径");
#ifdef _WIN32
    check(probe->system.path.find('/') == std::string::npos,
          "探测到的路径用平台原生分隔符（前斜杠路径 cmd.exe 会报找不到路径）");
#endif
    check(!probe->versionSource, "没有官方版本源的语言标 versionSource=false");
    const std::map<std::string, midware::runtime::SystemEnv> found = mgr.scanSystem("sysprobe");
    check(found.count("sysprobe") == 1, "按语言重新扫描有结果");
    if (found.count("sysprobe")) {
        check(found.at("sysprobe").found, "重新扫描仍然探测到");
        checkStr(found.at("sysprobe").version, "1.2.3", "重新扫描抽到的版本号一致");
    }
    const std::map<std::string, midware::runtime::SystemEnv> none = mgr.scanSystem("nosuch");
    check(none.empty(), "扫不存在的语言返回空（该语言未启用）");
}

/// 场景 12：激活态 = system（用系统环境：不写 shim、不前置 PATH；可切回 memoc 版本）。
void scenarioSystemActivate(midware::runtime::RuntimeManager& mgr, const std::string& storage,
                            const std::string& exeDir) {
    writeFile(exeDir + "/runtime/sysprobe/1.0.0/probe.exe", "builtin-probe");
    std::string err;
    check(mgr.activate("sysprobe", "1.0.0", Scope::Global, std::string(), &err), "先启用 memoc 托管版本");
    check(fs::exists(memoc::util::utf8Path(storage + "/shims/sysprobe.cmd")), "托管版本写出 shim");
    check(mgr.activate("sysprobe", "system", Scope::Global, std::string(), &err), "切到系统环境成功");
    if (!err.empty()) std::printf("       错误：%s\n", err.c_str());
    const Snapshot snap = mgr.list(Scope::Global, std::string(), &err);
    const midware::runtime::LangRow* probe = findLang(snap, "sysprobe");
    checkStr(probe ? probe->current : "", "system", "当前版本记成 system");
    check(!fs::exists(memoc::util::utf8Path(storage + "/shims/sysprobe.cmd")), "切到系统环境后 shim 被删掉");
    std::map<std::string, std::string> env;
    mgr.applyEnv(&env);
    const std::string prefix = env[proc::kEnvPathPrepend];
    check(prefix.find("sysprobe") == std::string::npos, "system 状态下 memoc 段不含该语言的目录");
    check(mgr.activate("sysprobe", "1.0.0", Scope::Global, std::string(), &err), "能切回 memoc 托管版本");
    check(fs::exists(memoc::util::utf8Path(storage + "/shims/sysprobe.cmd")), "切回后 shim 重新写出");
    std::map<std::string, std::string> env2;
    mgr.applyEnv(&env2);
    check(env2[proc::kEnvPathPrepend].find("sysprobe") != std::string::npos,
          "切回后 memoc 段重新含该语言的目录");
}

/// 场景 13：按语言刷新版本列表（给了 lang ⇒ 只刷这一门）。
void scenarioRefreshByLang(midware::runtime::RuntimeManager& mgr) {
    std::vector<std::string> updated;
    std::vector<midware::runtime::JobFailure> failed;
    std::string err;
    const bool ok = mgr.refresh("node", "zh", &updated, &failed, &err);
    check(ok, "按语言刷新执行完成（不崩）");
    check(updated.empty(), "被点名语言刷新失败时不写 updated");
    check(failed.size() == 1, "只有被点名的那一门进了 failed（没顺带刷别的语言）");
    if (!failed.empty()) checkStr(failed[0].lang, "node", "failed 里记的是被点名的那门语言");
    if (!failed.empty()) check(!failed[0].code.empty(), "失败项带机器可读的原因码");
}

/// 场景 14：探测命令必须用**平台原生路径**（前斜杠路径 cmd.exe 会报「找不到指定的路径」）。
void scenarioProbeOutput() {
    std::string out;
    const int rc1 = runToolCapture("cmd.exe", "/c echo 7.8.9", &out);
    check(rc1 == 0 && out.find("7.8.9") != std::string::npos, "裸名 cmd 能回显输出");
    out.clear();
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = true;
    proc::Proc p = proc::Start(memoc::util::utf8ToWide("C:\\Windows\\System32\\cmd.exe"),
                               memoc::util::utf8ToWide("/c echo 7.8.9"), opt);
    unsigned long code = 0;
    if (p.pid != 0 && proc::WaitExit(p, 5000, &code)) {
        std::string chunk;
        while (proc::ReadFrom(p, chunk, false, 0)) out += chunk;
    }
    check(out.find("7.8.9") != std::string::npos, "原生路径 + 等退出后再读 ⇒ 也能拿到输出");
}

}  // namespace

/// 跑全部场景（从 main 拆出来：main 只做环境准备与调度，体长控制在 50 行内）。
void runAllScenarios(midware::runtime::RuntimeManager& mgr, const std::string& storage,
                     const std::string& exeDir, const std::string& localRoot,
                     const std::string& tmp) {
    scenarioCatalog(exeDir);
    scenarioVersions(mgr, storage, exeDir);
    scenarioActions(mgr, storage);
    scenarioExtract(tmp);
    scenarioInstall(mgr);
    scenarioAutoActivate(mgr, exeDir);
    scenarioEnvInjection(mgr, storage);
    scenarioPathInvariant();
    scenarioShellCommands();
    scenarioLongPath();
    scenarioSystemEnv(mgr);
    scenarioSystemActivate(mgr, storage, exeDir);
    scenarioRefreshByLang(mgr);
    scenarioProbeOutput();
    const char* realCat = std::getenv("MEMOC_TEST_CATALOG_DIR");
    runEnvScenarios(mgr, storage, exeDir, localRoot, realCat ? realCat : "");
    runLayoutScenarios(tmp);
    runInstallScenarios(mgr, tmp, exeDir);
    runCleanupScenarios(mgr, storage);
    runRedirectScenario(mgr, tmp, exeDir);
    runStallScenario(tmp);
    runConnectTimeoutScenario();
    runConnectHangScenario();
    runEventScenarios(mgr);
    runSourceScenarios();
    // 🔴 放最后：它会把 catalog 换成「慢源」版本（后面的场景不再需要真实 catalog）。
    runJobScenarios(mgr, exeDir);
}

int main() {
    const std::string tmp =
        (fs::temp_directory_path() / ("memoc_runtime_test_" +
                                      std::to_string(static_cast<long long>(::time(nullptr)))))
            .string();
    const std::string storage = tmp + "/workspace";
    const std::string exeDir = tmp + "/exe";
    const std::string localRoot = tmp + "/localroots";
    std::error_code ec;
    fs::remove_all(memoc::util::utf8Path(tmp), ec);
    fs::create_directories(memoc::util::utf8Path(exeDir + "/.memoc"), ec);
    fs::create_directories(memoc::util::utf8Path(storage), ec);
    fs::create_directories(memoc::util::utf8Path(localRoot), ec);
#ifdef _WIN32
    _putenv_s("MEMOC_STORAGE_ROOT", storage.c_str());
#endif

    writeFile(exeDir + "/.memoc/runtime_catalog.yaml", testCatalog(localRoot));
    auto& mgr = midware::runtime::RuntimeManager::instance();
    check(mgr.init(storage, exeDir), "运行时管理器初始化成功");

    runAllScenarios(mgr, storage, exeDir, localRoot, tmp);

    std::printf("============\n");
    std::printf("Total: %d/%d\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
