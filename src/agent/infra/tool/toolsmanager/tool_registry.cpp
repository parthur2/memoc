// tool/toolsmanager/tool_registry.cpp —— 进程级工具注册表：内置工具的唯一定义/执行来源。
#include "infra/tool/toolsmanager/tool_registry.h"

#include "infra/tool/builtin/file_delete/file_delete.h"
#include "infra/tool/builtin/file_dir/file_dir.h"
#include "infra/tool/builtin/file_edit/file_edit.h"
#include "infra/tool/builtin/file_move/file_move.h"
#include "infra/tool/builtin/file_read/file_read.h"
#include "infra/tool/builtin/file_write/file_write.h"
#include "infra/tool/builtin/grep_read/grep_read.h"
#include "infra/tool/builtin/grep_search/grep_search.h"
#include "infra/tool/builtin/proc/proc.h"
#include "infra/tool/builtin/shell/shell.h"
#include "infra/tool/builtin/skill/skill.h"
#include "infra/tool/builtin/sleep/sleep.h"
#include "infra/tool/builtin/web_search/web_search.h"

#include <mutex>

namespace agent::infra::tool_registry {

namespace {

std::mutex& storeMutex() {
    static std::mutex m;
    return m;
}

std::vector<Entry>& store() {
    static std::vector<Entry> v;
    return v;
}

bool& builtinLoaded() {
    static bool loaded = false;
    return loaded;
}

// 把内置工具模块登记进注册表（首次访问时调用一次；调用方持锁）。
// 规则：一个工具 = 一个模块 = 一条注册；模块内有多个工具时逐条登记、共用同一个执行器。
void loadBuiltinLocked() {
    if (builtinLoaded()) return;
    builtinLoaded() = true;
    std::vector<Entry>& v = store();
    v.push_back({builtin::file_read::def(), &builtin::file_read::run, true});
    v.push_back({builtin::file_write::def(), &builtin::file_write::run, true});
    v.push_back({builtin::file_edit::def(), &builtin::file_edit::run, true});
    v.push_back({builtin::file_dir::def(), &builtin::file_dir::run, true});
    v.push_back({builtin::file_delete::def(), &builtin::file_delete::run, true});
    v.push_back({builtin::file_move::def(), &builtin::file_move::run, true});
    v.push_back({builtin::shell::def(), &builtin::shell::run, true});
    v.push_back({builtin::sleep::def(), &builtin::sleep::run, true});
    v.push_back({builtin::grep_search::defs().front(), &builtin::grep_search::run, true});
    v.push_back({builtin::grep_read::defs().front(), &builtin::grep_read::run, true});
    v.push_back({builtin::skill::defs().front(), &builtin::skill::run, true});
    v.push_back({builtin::web_search::defs().front(), &builtin::web_search::run, true});
    for (const ToolDef& d : builtin::proc::defs()) {
        v.push_back({d, &builtin::proc::run, true});
    }
}

}  // namespace

std::vector<Entry> all() {
    std::lock_guard<std::mutex> g(storeMutex());
    loadBuiltinLocked();
    return store();
}

bool find(const std::string& name, Entry* out) {
    std::lock_guard<std::mutex> g(storeMutex());
    loadBuiltinLocked();
    for (const Entry& e : store()) {
        if (e.def.name == name) {
            if (out) *out = e;
            return true;
        }
    }
    return false;
}

void upsert(const ToolDef& def, Executor exec) {
    std::lock_guard<std::mutex> g(storeMutex());
    loadBuiltinLocked();
    std::vector<Entry>& v = store();
    for (Entry& e : v) {
        if (e.def.name != def.name) continue;
        if (!def.description.empty() || !def.parameters_json.empty()) e.def = def;
        if (exec) e.exec = exec;
        return;
    }
    Entry e;
    e.def = def;
    e.exec = exec;
    v.push_back(e);
}

}  // namespace agent::infra::tool_registry
