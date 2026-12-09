// midware/project/project_bridge_runtime.cpp —— 语言与版本管理桥命令（列表/切换/安装/删除/刷新/添加/清理）
#include "project_bridge_internal.h"
#include "../_util/midware_runtime.h"
#include "../config/ui_config.h"
#include "../runtime/runtime_events.h"
#include "../runtime/runtime_jobs.h"
#include "../runtime/runtime_manager.h"
#include "../runtime/runtime_types.h"

#include <map>
#include <string>
#include <vector>

namespace midware {

namespace {

using runtime::Scope;
using runtime::VersionRow;

/// 入参里的作用域（缺省 = 全局）。
Scope scopeOf(const Value& a) {
    return getStr(a, "scope", "global") == "project" ? Scope::Project : Scope::Global;
}

/// 一条版本 → JSON（字段名与前端 runtime.js 逐字对齐）。
Value versionVal(const VersionRow& v) {
    Value o = obj();
    o.obj["version"] = str(v.version);
    o.obj["tag"] = str(v.tag);
    o.obj["url"] = str(v.url);
    o.obj["size"] = num(v.size);
    o.obj["size_text"] = str(runtime::formatBytes(v.size));
    o.obj["installed"] = boolean(v.installed);
    o.obj["builtin"] = boolean(v.builtin);
    o.obj["current"] = boolean(v.current);
    o.obj["dir"] = str(v.dir);
    o.obj["install_state"] = str(v.installState);
    o.obj["install_error"] = str(v.installError);
    o.obj["install_percent"] = num(v.installPercent);
    return o;
}

/// 一条本地环境 → JSON。
Value localEnvVal(const runtime::LocalEnvRow& e) {
    Value o = obj();
    o.obj["id"] = num(e.id);
    o.obj["version"] = str(e.version);
    o.obj["dir"] = str(e.dir);
    o.obj["exe_path"] = str(e.exePath);
    o.obj["flavor"] = str(e.flavor);
    o.obj["current"] = boolean(e.current);
    return o;
}

/// 一门语言 → JSON。
Value langVal(const runtime::LangRow& row) {
    Value o = obj();
    o.obj["id"] = str(row.id);
    o.obj["name"] = str(row.name);
    o.obj["current"] = str(row.current);
    o.obj["current_env_id"] = num(row.currentEnvId);
    o.obj["current_env_source"] = str(row.currentEnvSource);
    Value versions = arr();
    for (const auto& v : row.versions) versions.arr.push_back(versionVal(v));
    o.obj["versions"] = versions;
    o.obj["version_source"] = boolean(row.versionSource);
    Value sys = obj();
    sys.obj["found"] = boolean(row.system.found);
    sys.obj["version"] = str(row.system.version);
    sys.obj["path"] = str(row.system.path);
    sys.obj["exe"] = str(row.system.exe);
    o.obj["system"] = sys;
    Value locals = arr();
    for (const auto& e : row.localEnvs) locals.arr.push_back(localEnvVal(e));
    o.obj["local_envs"] = locals;
    return o;
}

/// 取语言与版本两个必填入参；缺任一返回 false。
bool needLangVer(const Value& a, std::string* lang, std::string* ver) {
    *lang = getStr(a, "lang");
    *ver = getStr(a, "version");
    return !lang->empty() && !ver->empty();
}

/// 起一个后台任务并把 job_id 回给前端（耗时操作不在 UI 线程上跑）。
Value jobRes(long long jobId) {
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["job_id"] = num(jobId);
    return o;
}

/// 从入参取 job_id（缺省 0 = 非法）。
long long jobIdOf(const Value& a) {
    return getLL(a, "job_id", 0);
}

}  // namespace

// runtime_list { scope?, project_path?, since_event_id? } —— 语言与版本快照 + 安装事件增量。
std::string cmdRuntimeList(const Value& a, int reqId) {
    std::string err;
    const runtime::Snapshot snap = runtimeManager().list(scopeOf(a), getStr(a, "project_path"), &err);
    if (!err.empty()) return errRes(err, reqId);
    Value langs = arr();
    for (const auto& l : snap.languages) langs.arr.push_back(langVal(l));
    Value available = arr();
    for (const auto& d : snap.available) {
        Value o = obj();
        o.obj["id"] = str(d.id);
        o.obj["name"] = str(d.name);
        available.arr.push_back(o);
    }
    // 安装事件增量：界面拿事件 id 当游标，安装完成 / 失败的判定与文案都在后端。
    const long long since = getLL(a, "since_event_id", 0);
    Value events = arr();
    for (const auto& ev : runtime::InstallEvents::instance().since(since)) {
        Value o = obj();
        o.obj["id"] = num(ev.id);
        o.obj["lang"] = str(ev.lang);
        o.obj["version"] = str(ev.version);
        o.obj["type"] = str(ev.type);
        o.obj["message"] = str(ev.message);
        events.arr.push_back(o);
    }
    Value o = obj();
    o.obj["scope"] = str(snap.scope);
    o.obj["languages"] = langs;
    o.obj["available"] = available;
    o.obj["events"] = events;
    return okRes(std::move(o), reqId);
}

// runtime_activate { lang, version | env_id, scope?, project_path? } —— 切换当前版本。
// env_id 是环境登记表里的数字 ID（切到本地已装环境）；version 是 memoc 托管的版本号。
std::string cmdRuntimeActivate(const Value& a, int reqId) {
    const std::string lang = getStr(a, "lang");
    if (lang.empty()) return errRes("runtime_activate: 缺 lang", reqId);
    const Value* envIdV = a.get("env_id");
    const long long envId = envIdV ? static_cast<long long>(envIdV->asNumber()) : 0;
    const bool hasEnvId = (envId > 0);
    const std::string ver = getStr(a, "version");
    std::string err;
    if (hasEnvId) {
        if (!runtimeManager().activateLocal(lang, envId, scopeOf(a), getStr(a, "project_path"), &err))
            return errRes(err, reqId);
    } else {
        if (ver.empty()) return errRes("runtime_activate: 缺 version / env_id", reqId);
        if (!runtimeManager().activate(lang, ver, scopeOf(a), getStr(a, "project_path"), &err))
            return errRes(err, reqId);
    }
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["lang"] = str(lang);
    o.obj["version"] = str(ver);
    if (hasEnvId) o.obj["env_id"] = num(static_cast<double>(envId));
    return okRes(std::move(o), reqId);
}

// runtime_install { lang, version } —— 发起安装（走全局下载管理器，tag = runtime:<lang>:<version>）。
std::string cmdRuntimeInstall(const Value& a, int reqId) {
    std::string lang;
    std::string ver;
    if (!needLangVer(a, &lang, &ver)) return errRes("runtime_install: 缺 lang / version", reqId);
    std::string tag;
    long long id = 0;
    std::string err;
    if (!runtimeManager().install(lang, ver, &tag, &id, &err)) return errRes(err, reqId);
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["tag"] = str(tag);
    o.obj["download_id"] = num(id);
    return okRes(std::move(o), reqId);
}

// runtime_remove { lang, version } —— 起一个后台删除任务（**立即回** job_id；删目录树很慢）。
std::string cmdRuntimeRemove(const Value& a, int reqId) {
    std::string lang;
    std::string ver;
    if (!needLangVer(a, &lang, &ver)) return errRes("runtime_remove: 缺 lang / version", reqId);
    return okRes(jobRes(runtimeManager().startRemove(lang, ver)), reqId);
}

// runtime_remove_result { job_id } —— 取删除任务结果；done=false 表示还在跑。
std::string cmdRuntimeRemoveResult(const Value& a, int reqId) {
    const long long jobId = jobIdOf(a);
    if (jobId <= 0) return errRes("runtime_remove_result: 缺 job_id", reqId);
    runtime::JobState st;
    if (!runtime::RuntimeJobs::instance().get(jobId, &st)) {
        return errRes("runtime_remove_result: 任务不存在或已过期", reqId);
    }
    Value o = obj();
    o.obj["done"] = boolean(st.done);
    if (!st.done) return okRes(std::move(o), reqId);
    // 🔴 字段叫 success 不叫 ok：okRes 会把 ok 覆盖成 true ⇒ 用 ok 表达「任务失败」会被冲掉。
    o.obj["success"] = boolean(st.ok);
    o.obj["err"] = str(st.err);
    return okRes(std::move(o), reqId);
}

// runtime_refresh { lang? } —— 起一个后台刷新任务（**立即回** job_id，不等网络）。
// 给了 lang ⇒ 只刷这一门语言（前端每个语言页签各有一个刷新按钮）；不给 ⇒ 刷全部。
// 界面语言（ui.language）决定先用哪个版本源：中文 ⇒ 国内镜像；英文 ⇒ GitHub 原址。
std::string cmdRuntimeRefresh(const Value& a, int reqId) {
    const std::string uiLang = UiConfig::loadOrDefault().ui_language;
    return okRes(jobRes(runtimeManager().startRefresh(getStr(a, "lang"), uiLang)), reqId);
}

// runtime_refresh_result { job_id } —— 取刷新任务结果；done=false 表示还在跑。
std::string cmdRuntimeRefreshResult(const Value& a, int reqId) {
    const long long jobId = jobIdOf(a);
    if (jobId <= 0) return errRes("runtime_refresh_result: 缺 job_id", reqId);
    runtime::JobState st;
    if (!runtime::RuntimeJobs::instance().get(jobId, &st)) {
        return errRes("runtime_refresh_result: 任务不存在或已过期", reqId);
    }
    Value o = obj();
    o.obj["done"] = boolean(st.done);
    if (!st.done) return okRes(std::move(o), reqId);
    Value upd = arr();
    for (const auto& u : st.updated) upd.arr.push_back(str(u));
    // 失败项带原因码（前端按码本地化；没有码就用后端给的可读原因）。
    Value fail = arr();
    for (const auto& f : st.failed) {
        Value fo = obj();
        fo.obj["lang"] = str(f.lang);
        fo.obj["code"] = str(f.code);
        fo.obj["message"] = str(f.message);
        fail.arr.push_back(std::move(fo));
    }
    o.obj["updated"] = upd;
    o.obj["failed"] = fail;
    o.obj["err"] = str(st.err);
    return okRes(std::move(o), reqId);
}

// runtime_scan_system { lang? } —— 起一个后台探测任务（立即回 job_id）。
// 给了 lang ⇒ 只探这一门；不给 ⇒ 全探。
std::string cmdRuntimeScanSystem(const Value& a, int reqId) {
    return okRes(jobRes(runtimeManager().startScanSystem(getStr(a, "lang"))), reqId);
}

// runtime_scan_system_result { job_id } —— 取系统探测任务结果；done=false 表示还在跑。
std::string cmdRuntimeScanSystemResult(const Value& a, int reqId) {
    const long long jobId = jobIdOf(a);
    if (jobId <= 0) return errRes("runtime_scan_system_result: 缺 job_id", reqId);
    runtime::JobState st;
    if (!runtime::RuntimeJobs::instance().get(jobId, &st)) {
        return errRes("runtime_scan_system_result: 任务不存在或已过期", reqId);
    }
    Value o = obj();
    o.obj["done"] = boolean(st.done);
    if (!st.done) return okRes(std::move(o), reqId);
    Value items = arr();
    for (const auto& kv : st.systems) {
        Value it = obj();
        it.obj["lang"] = str(kv.first);
        it.obj["found"] = boolean(kv.second.found);
        it.obj["version"] = str(kv.second.version);
        it.obj["path"] = str(kv.second.path);
        it.obj["exe"] = str(kv.second.exe);
        items.arr.push_back(it);
    }
    o.obj["systems"] = items;
    return okRes(std::move(o), reqId);
}

// runtime_scan_local { lang? } —— 起一个后台本地扫描任务（立即回 job_id）。
// 给了 lang ⇒ 只扫这一门；不给 ⇒ 全扫。
std::string cmdRuntimeScanLocal(const Value& a, int reqId) {
    return okRes(jobRes(runtimeManager().startScanLocal(getStr(a, "lang"))), reqId);
}

// runtime_scan_local_result { job_id } —— 取本地扫描任务结果；done=false 表示还在跑。
std::string cmdRuntimeScanLocalResult(const Value& a, int reqId) {
    const long long jobId = jobIdOf(a);
    if (jobId <= 0) return errRes("runtime_scan_local_result: 缺 job_id", reqId);
    runtime::JobState st;
    if (!runtime::RuntimeJobs::instance().get(jobId, &st)) {
        return errRes("runtime_scan_local_result: 任务不存在或已过期", reqId);
    }
    Value o = obj();
    o.obj["done"] = boolean(st.done);
    if (!st.done) return okRes(std::move(o), reqId);
    Value langs = obj();
    for (const auto& kv : st.locals) {
        Value items = arr();
        for (const auto& e : kv.second) {
            Value it = obj();
            it.obj["id"] = num(e.id);
            it.obj["version"] = str(e.version);
            it.obj["dir"] = str(e.dir);
            it.obj["exe_path"] = str(e.exePath);
            it.obj["flavor"] = str(e.flavor);
            items.arr.push_back(it);
        }
        langs.obj[kv.first] = items;
    }
    o.obj["langs"] = langs;
    return okRes(std::move(o), reqId);
}

// runtime_add { lang } —— 添加一种语言。
std::string cmdRuntimeAdd(const Value& a, int reqId) {
    const std::string lang = getStr(a, "lang");
    if (lang.empty()) return errRes("runtime_add: 缺 lang", reqId);
    std::string err;
    if (!runtimeManager().addLang(lang, &err)) return errRes(err, reqId);
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["lang"] = str(lang);
    return okRes(std::move(o), reqId);
}

// runtime_cleanup {} —— 起一个后台清理任务（**立即回** job_id；可能删很多目录树）。
std::string cmdRuntimeCleanup(int reqId) {
    return okRes(jobRes(runtimeManager().startCleanup()), reqId);
}

// runtime_cleanup_result { job_id } —— 取清理任务结果；done=false 表示还在跑。
std::string cmdRuntimeCleanupResult(const Value& a, int reqId) {
    const long long jobId = jobIdOf(a);
    if (jobId <= 0) return errRes("runtime_cleanup_result: 缺 job_id", reqId);
    runtime::JobState st;
    if (!runtime::RuntimeJobs::instance().get(jobId, &st)) {
        return errRes("runtime_cleanup_result: 任务不存在或已过期", reqId);
    }
    Value o = obj();
    o.obj["done"] = boolean(st.done);
    if (!st.done) return okRes(std::move(o), reqId);
    o.obj["success"] = boolean(st.ok);
    o.obj["removed"] = num(st.removed);
    o.obj["err"] = str(st.err);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
