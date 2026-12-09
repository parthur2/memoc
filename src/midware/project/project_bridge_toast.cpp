// project_bridge_toast.cpp —— 提示/事件日志的 bridge 命令（落库 + 查最近若干条）。
// 前端 toast 已取消显示 ⇒ 所有提示文案经 log_toast 落 registry.db.toast_log。
#include "project_bridge_internal.h"

#include "../_util/midware_storage.h"
#include "../_util/toast_log_sink.h"

namespace midware {

namespace {

// 一行日志 → JSON 对象（字段名与前端/CLI 读取口径一致）。
Value toastRowVal(const ToastLogRow& t) {
    Value v = obj();
    v.obj["id"] = num(t.id);
    v.obj["ts"] = num(t.ts);
    v.obj["source"] = str(t.source);
    v.obj["category"] = str(t.category);
    v.obj["level"] = str(t.level);
    v.obj["message"] = str(t.message);
    v.obj["extra"] = str(t.extra);
    return v;
}

}  // namespace

// log_toast {message, source?, category?, level?, extra?} → {ok, id}
std::string cmdLogToast(const Value& a, int reqId) {
    const std::string message = getStr(a, "message");
    if (message.empty()) return errRes("log_toast: message 为空", reqId);
    const std::string source = getStr(a, "source", "ui");
    const std::string category = getStr(a, "category", "toast");
    const std::string level = getStr(a, "level", "info");
    const std::string extra = getStr(a, "extra");
    logNotice(source, category, level, message, extra);
    Value o = obj();
    o.obj["ok"] = boolean(true);
    return okRes(std::move(o), reqId);
}

// list_toast_log {limit?, category?} → {ok, rows[]}
std::string cmdListToastLog(const Value& a, int reqId) {
    const int limit = static_cast<int>(getLL(a, "limit", 100));
    const std::string category = getStr(a, "category");
    std::string err;
    const auto rows = Store::instance().listToastLogs(limit, category, &err);
    if (!err.empty()) return errRes("list_toast_log: " + err, reqId);
    std::vector<Value> vals;
    vals.reserve(rows.size());
    for (const auto& t : rows) vals.push_back(toastRowVal(t));
    Value o = obj();
    o.obj["rows"] = arrOf(vals);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
