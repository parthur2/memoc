// runtime_env_test.cpp —— 环境登记表自测：登记表 / 激活态兼容 / 扫本地多版本 / 切本地 / 环境包
// 被测对象 = src/midware/runtime/runtime_envs.* + runtime_manager_env.cpp；不依赖本机真实安装。
#include "../../../src/midware/runtime/runtime_catalog.h"
#include "../../../src/midware/runtime/runtime_envs.h"
#include "../../../src/midware/runtime/runtime_manager.h"
#include "../../../src/midware/runtime/runtime_store.h"
#include "../../../src/utils/process.h"
#include "../../../src/utils/support/path_util.h"
#include "runtime_test_shared.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

namespace fs = std::filesystem;
using midware::runtime::RuntimeManager;
using midware::runtime::Scope;
using midware::runtime::Snapshot;

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;

/// 断言一条结果成立。
void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

/// 断言两个字符串相等。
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

/// 找一门语言；找不到返回 nullptr。
const midware::runtime::LangRow* findLang(const Snapshot& s, const std::string& id) {
    for (const auto& l : s.languages) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

/// 场景 15：环境登记表（同目录 ⇒ 同一 ID；不同目录 ⇒ 不同 ID；落盘后重读一致）。
void scenarioEnvRegistry(RuntimeManager& mgr, const std::string& storage) {
    auto& reg = mgr.envs();
    const std::string dirA = storage + "/envs/A";
    const std::string dirB = storage + "/envs/B";
    const long long idA1 = reg.ensure("node", "1.0.0", dirA, midware::runtime::EnvSource::Memoc, "");
    const long long idA2 = reg.ensure("node", "1.0.0", dirA, midware::runtime::EnvSource::Memoc, "");
    const long long idB = reg.ensure("node", "1.0.0", dirB, midware::runtime::EnvSource::Memoc, "");
    check(idA1 > 0, "登记表分配了数字 ID");
    check(idA1 == idA2, "同一个目录重复登记 ⇒ 复用同一个 ID");
    check(idA1 != idB, "不同目录 ⇒ 不同 ID");
    check(reg.save(), "登记表落盘成功");
    check(fs::exists(memoc::util::utf8Path(storage + "/runtime/envs.json")), "envs.json 写到位");
    midware::runtime::EnvRegistry reloaded(storage + "/runtime/envs.json");
    reloaded.load();
    midware::runtime::EnvEntry a;
    midware::runtime::EnvEntry b;
    check(reloaded.byId(idA1, &a), "重新读表能按 ID 查到环境");
    checkStr(a.dir, dirA, "重新读表的目录一致");
    check(reloaded.byDir(dirB, &b), "重新读表能按目录查到环境");
    check(b.id == idB, "按目录查到的 ID 一致");
}

/// 场景 16：激活态读时兼容（旧版本字符串 / 数字 ID 都能解析出同一个目录）。
void scenarioActiveCompat(RuntimeManager& mgr, const std::string& storage,
                          const std::string& exeDir) {
    writeFile(exeDir + "/runtime/sysprobe/2.0.0/probe.exe", "builtin-probe2");
    std::string err;
    midware::runtime::RuntimeStore store(storage, exeDir);
    std::map<std::string, std::string> oldState;
    oldState["sysprobe"] = "2.0.0";
    check(store.writeState(Scope::Global, std::string(), oldState), "写旧式激活态成功");
    const Snapshot snapOld = mgr.list(Scope::Global, std::string(), &err);
    const auto* probeOld = findLang(snapOld, "sysprobe");
    checkStr(probeOld ? probeOld->current : "", "2.0.0", "旧版本字符串能解析出版本号");
    check(probeOld && probeOld->currentEnvId > 0, "旧版本字符串补登记出环境 ID");
    std::map<std::string, std::string> envOld;
    mgr.applyEnv(&envOld);
    check(envOld[proc::kEnvPathPrepend].find("2.0.0") != std::string::npos,
          "旧版本字符串解析出的目录进了 PATH");
    const long long oldId = probeOld ? probeOld->currentEnvId : 0;
    std::map<std::string, std::string> newState;
    newState["sysprobe"] = std::to_string(oldId);
    check(store.writeState(Scope::Global, std::string(), newState), "写 ID 式激活态成功");
    const Snapshot snapNew = mgr.list(Scope::Global, std::string(), &err);
    const auto* probeNew = findLang(snapNew, "sysprobe");
    checkStr(probeNew ? probeNew->current : "", "2.0.0", "数字 ID 解析出同一个版本号");
    check(probeNew && probeNew->currentEnvId == oldId, "数字 ID 解析出同一个环境 ID");
    std::map<std::string, std::string> envNew;
    mgr.applyEnv(&envNew);
    check(envOld[proc::kEnvPathPrepend] == envNew[proc::kEnvPathPrepend],
          "两种写法解析出同一份 PATH");
}

/// 场景 17：扫本地多版本环境（临时目录 ⇒ 可重复；ID 按目录复用）。
void scenarioScanLocal(RuntimeManager& mgr, const std::string& root) {
    writeFile(root + "/v1.0.0/node.exe", "bin");
    writeFile(root + "/v1.0.0/version.txt", "v1.0.0");
    writeFile(root + "/v2.0.0/node.exe", "bin");
    writeFile(root + "/v2.0.0/version.txt", "v2.0.0");
    writeFile(root + "/v3.0.0/node.exe", "bin");
    writeFile(root + "/v3.0.0/version.txt", "v3.0.0");
    const auto found = mgr.scanLocal("localscan");
    check(found.count("localscan") == 1, "扫到 localscan 这一门语言");
    if (!found.count("localscan")) return;
    const auto& rows = found.at("localscan");
    check(rows.size() == 3, "临时目录下扫出 3 个本地版本");
    if (rows.size() == 3) {
        checkStr(rows[0].version, "3.0.0", "本地版本按版本号降序");
        check(rows[0].id > 0, "本地环境有数字 ID");
        check(!rows[0].exePath.empty(), "本地环境带可执行文件路径");
        check(!rows[0].dir.empty(), "本地环境带目录");
    }
    const auto again = mgr.scanLocal("localscan");
    check(again.count("localscan") == 1, "重复扫描仍有结果");
    if (again.count("localscan") && rows.size() == again.at("localscan").size()) {
        check(rows[0].id == again.at("localscan")[0].id, "同一目录重复扫描 ⇒ ID 复用");
    }
}

/// 找某个版本号的本地环境 ID（找不到返回 0）。
long long localIdOfVersion(const std::map<std::string, std::vector<midware::runtime::LocalEnvRow>>& found,
                            const std::string& lang, const std::string& version) {
    const auto it = found.find(lang);
    if (it == found.end()) return 0;
    for (const auto& r : it->second) {
        if (r.version == version) return r.id;
    }
    return 0;
}

/// 场景 18：切到本地环境（只移动指针；托管版本仍在磁盘上；能切回来）。
void scenarioActivateLocal(RuntimeManager& mgr, const std::string& storage, const std::string& root) {
    writeFile(root + "/v1.0.0/node.exe", "bin");
    writeFile(root + "/v1.0.0/version.txt", "v1.0.0");
    writeFile(storage + "/runtimes/localscan/9.9.9/node.exe", "managed-binary");
    std::string err;
    const auto found = mgr.scanLocal("localscan");
    check(found.count("localscan") == 1, "切本地前先扫到本地环境");
    const long long localId = localIdOfVersion(found, "localscan", "1.0.0");
    check(localId > 0, "找到版本 1.0.0 的本地环境");
    if (localId <= 0) return;
    check(mgr.activateLocal("localscan", localId, Scope::Global, std::string(), &err),
          "切到本地环境成功");
    if (!err.empty()) std::printf("       错误：%s\n", err.c_str());
    check(fs::exists(memoc::util::utf8Path(storage + "/runtimes/localscan/9.9.9")),
          "切到本地后 memoc 托管版本仍在磁盘上（没被删）");
    const Snapshot snapLocal = mgr.list(Scope::Global, std::string(), &err);
    const auto* ls = findLang(snapLocal, "localscan");
    check(ls && ls->currentEnvSource == "local", "切到本地后激活来源标成 local");
    check(ls && ls->currentEnvId == localId, "切到本地后激活的就是那个 ID");
    std::map<std::string, std::string> envLocal;
    mgr.applyEnv(&envLocal);
    check(envLocal[proc::kEnvPathPrepend].find("v1.0.0") != std::string::npos,
          "切到本地后本地版本的目录进了 PATH");
    int removed = 0;
    check(mgr.cleanup(&removed, &err), "切到本地时清理执行成功");
    check(fs::exists(memoc::util::utf8Path(storage + "/runtimes/localscan/9.9.9")),
          "切到本地时清理不删 memoc 托管版本");
    check(mgr.activate("localscan", "9.9.9", Scope::Global, std::string(), &err), "能切回 memoc 托管版本");
    const Snapshot snapBack = mgr.list(Scope::Global, std::string(), &err);
    const auto* lb = findLang(snapBack, "localscan");
    check(lb && lb->currentEnvSource == "memoc", "切回后激活来源标成 memoc");
    check(lb && lb->current == "9.9.9", "切回后当前版本是托管版本");
}

/// 场景 19：环境包（env_vars 注入到 applyEnv 的输出里）。
void scenarioEnvBundle(RuntimeManager& mgr, const std::string& root) {
    writeFile(root + "/v1.0.0/node.exe", "bin");
    writeFile(root + "/v1.0.0/version.txt", "v1.0.0");
    std::string err;
    const auto found = mgr.scanLocal("localscan");
    const long long localId = localIdOfVersion(found, "localscan", "1.0.0");
    check(localId > 0, "环境包场景找到版本 1.0.0 的本地环境");
    if (localId <= 0) return;
    check(mgr.activateLocal("localscan", localId, Scope::Global, std::string(), &err),
          "切到本地环境准备注入环境变量");
    std::map<std::string, std::string> env;
    mgr.applyEnv(&env);
    const auto it = env.find("LOCALSCRAN_HOME");
    check(it != env.end(), "applyEnv 交出的环境里有环境包变量");
    if (it != env.end()) {
        check(it->second.find("v1.0.0") != std::string::npos, "环境包变量的值指向激活环境目录");
    }
}

}  // namespace

/// 场景 20：家族（flavors）配置解析正确（各家族有自己的根 / 深度 / 版本号来源）。
void scenarioFlavors() {
    const midware::runtime::LangDef* cf = midware::runtime::Catalog::instance().find("cppfam");
    check(cf != nullptr, "catalog 里有 cppfam（C++ 家族）");
    if (!cf) return;
    check(cf->flavors.size() == 2, "cppfam 配了 2 个家族");
    bool hasMsvc = false;
    bool hasMingw = false;
    for (const auto& f : cf->flavors) {
        if (f.name == "msvc") {
            hasMsvc = true;
            check(f.versionFromDir, "msvc 家族标了 version_from_dir");
            check(f.localDepth == 1, "msvc 家族的 local_depth 是 1");
            checkStr(f.localExeRel, "bin\\cl.exe", "msvc 家族的 local_exe_rel 正确");
        }
        if (f.name == "mingw") {
            hasMingw = true;
            check(f.localDepth == 2, "mingw 家族的 local_depth 是 2");
            check(f.localRoots.size() == 1, "mingw 家族配了 1 个根目录");
        }
    }
    check(hasMsvc, "家族里有 msvc");
    check(hasMingw, "家族里有 mingw");
    const midware::runtime::LangDef* ls = midware::runtime::Catalog::instance().find("localscan");
    check(ls && ls->localDepth == 1, "localscan 的 local_depth 是 1");
    check(ls && ls->envVars.size() == 1, "localscan 配了 1 条环境包变量");
}

/// 真实 catalog 里的字段断言（node / qt / cpp / mingw / clang / java）。
void checkRealCatalogFields() {
    const midware::runtime::LangDef* node = midware::runtime::Catalog::instance().find("node");
    check(node != nullptr, "真实 catalog 里有 node");
    if (!node) return;
    check(node->localDepth == 1, "node 的 local_depth 解析为 1");
    checkStr(node->localExeRel, "node.exe", "node 的 local_exe_rel 解析正确");
    check(node->localRoots.size() == 1, "node 配了 1 个 local_roots");
    if (!node->localRoots.empty()) {
        check(node->localRoots[0].find("%APPDATA%") != std::string::npos,
              "node 的 local_roots 用了 %APPDATA% 占位");
    }
    const midware::runtime::LangDef* qt = midware::runtime::Catalog::instance().find("qt");
    check(qt && qt->localDepth == 2, "qt 的 local_depth 解析为 2（版本目录在第二层）");
    const midware::runtime::LangDef* cpp = midware::runtime::Catalog::instance().find("cpp");
    check(cpp != nullptr, "真实 catalog 里有 cpp（C++ 家族）");
    if (cpp) {
        check(cpp->flavors.size() == 1, "cpp 只留 msvc 一个家族（MinGW / Clang 各自独立成语言）");
        for (const auto& f : cpp->flavors) {
            if (f.name != "msvc") continue;
            check(f.versionFromDir, "msvc 家族标了 version_from_dir");
            check(f.localDepth == 1, "msvc 家族的 local_depth 是 1");
        }
    }
    const midware::runtime::LangDef* mingw = midware::runtime::Catalog::instance().find("mingw");
    check(mingw != nullptr, "真实 catalog 里有 mingw（独立语言）");
    check(mingw && mingw->versionsFormat == "github_release", "mingw 的版本源格式是 github_release");
    const midware::runtime::LangDef* clang = midware::runtime::Catalog::instance().find("clang");
    check(clang != nullptr, "真实 catalog 里有 clang（独立语言）");
    check(clang && clang->versionsFormat == "github_release", "clang 的版本源格式是 github_release");
    const midware::runtime::LangDef* java = midware::runtime::Catalog::instance().find("java");
    check(java && java->versionsFormat == "adoptium", "java 的版本源格式是 adoptium");
    check(java && java->installKind == "zip", "java 改成可托管（install_kind=zip）");
    check(java && java->envVars.size() == 1, "java 配了 1 条环境包变量");
}

/// 场景 21：真实 catalog 路径（由环境变量 MEMOC_TEST_CATALOG_DIR 指定）能解析并扫本地。
/// 参数：catalogDir = 真实交付目录（其下有 .memoc\runtime_catalog.yaml）。
void scenarioRealCatalog(RuntimeManager& mgr, const std::string& catalogDir) {
    if (catalogDir.empty()) {
        std::printf("[SKIP] 真实 catalog 场景（未给 MEMOC_TEST_CATALOG_DIR）\n");
        return;
    }
    midware::runtime::Catalog::instance().reload(catalogDir, nullptr);
    const auto& langs = midware::runtime::Catalog::instance().langs();
    check(!langs.empty(), "真实 catalog 解析出语言列表");
    checkRealCatalogFields();
    // 真机扫本地：node 走 nvm 目录、rust 走 rustup toolchains（本机没装 ⇒ 扫不到也不算错）。
    const auto found = mgr.scanLocal("");
    for (const auto& kv : found) {
        for (const auto& r : kv.second) {
            std::printf("       [real] %s id=%lld %s %s\n", kv.first.c_str(), r.id,
                        r.version.c_str(), r.dir.c_str());
        }
    }
    check(found.count("node") == 1 || found.count("node") == 0,
          "扫真实本地环境不崩（node 有没有取决于本机是否装了 nvm）");
}

/// 场景 22：adoptium 版本源解析（"jdk-25.0.5+8" ⇒ 版本号 25.0.5 + 构建号 8 + 下载地址）。
void scenarioAdoptium() {
    midware::runtime::LangDef def;
    def.id = "java";
    def.archiveUrl = "https://api.adoptium.net/v3/binary/version/jdk-{num}+{build}/windows/x64/jdk/hotspot/normal/eclipse";
    def.limit = 30;
    const std::string body = R"({"releases":["jdk-27+35","jdk-26.0.2.1+1","jdk-25.0.5+8"]})";
    std::string err;
    const auto list = midware::runtime::parseAdoptiumReleaseNames(def, body, &err);
    check(list.size() == 3, "adoptium 响应解析出 3 个版本");
    if (list.size() != 3) return;
    checkStr(list[0].version, "27", "jdk-27+35 归一化成版本号 27");
    checkStr(list[0].build, "35", "jdk-27+35 抽出构建号 35");
    checkStr(list[2].version, "25.0.5", "jdk-25.0.5+8 归一化成版本号 25.0.5");
    checkStr(list[2].build, "8", "jdk-25.0.5+8 抽出构建号 8");
    check(list[2].url.find("jdk-25.0.5+8") != std::string::npos, "下载地址带上了版本号与构建号");
}

/// 跑环境登记表相关的场景（storage / exeDir / localRoot 都是测试临时目录）。
void runEnvScenarios(RuntimeManager& mgr, const std::string& storage, const std::string& exeDir,
                     const std::string& localRoot, const std::string& realCatalogDir) {
    scenarioEnvRegistry(mgr, storage);
    scenarioActiveCompat(mgr, storage, exeDir);
    scenarioScanLocal(mgr, localRoot);
    scenarioActivateLocal(mgr, storage, localRoot);
    scenarioEnvBundle(mgr, localRoot);
    scenarioFlavors();
    scenarioAdoptium();
    scenarioRealCatalog(mgr, realCatalogDir);
}
