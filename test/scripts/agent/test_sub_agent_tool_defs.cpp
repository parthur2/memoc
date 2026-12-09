// test_sub_agent_tool_defs.cpp —— 验证 10 个调度工具「定义自身」的契约
// 覆盖:工具数/名字/描述长度/schema 可解析/参数名与必填项/名字不重复/isSchedulerTool。
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_types.h"

#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 规格里列出的 11 个工具名。
const std::vector<std::string>& expectedNames() {
    static const std::vector<std::string> kNames = {
        "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
        "agent_list", "agent_result", "agent_history",
        "conv_list", "conv_messages", "conv_roundlist"};
    return kNames;
}

// 每个工具允许出现的参数名(规格口径)。
std::map<std::string, std::vector<std::string>> expectedParams() {
    return {
        {"agent_invoke", {"title", "message", "agent_id", "model_mid", "timeout_sec"}},
        {"agent_spawn", {"tasks", "model_mid", "timeout_sec"}},
        {"agent_wait", {"subids", "mode", "timeout_sec"}},
        {"agent_resume", {"subids", "items", "instruction", "mode", "timeout_sec"}},
        {"agent_cancel", {"subids"}},
        {"agent_list", {"conv_id", "status", "limit", "offset"}},
        {"agent_result", {"subids", "conv_id"}},
        {"agent_history", {"subid", "stype", "round_id", "conv_id"}},
        {"conv_list", {"limit", "offset", "keyword", "project_id"}},
        {"conv_messages", {"conv_id", "limit", "offset"}},
        {"conv_roundlist", {"msg_id", "subid", "conv_id"}},
    };
}

// 每个工具的必填参数(规格口径)。
std::map<std::string, std::vector<std::string>> expectedRequired() {
    return {
        {"agent_invoke", {"title", "message", "agent_id"}},
        {"agent_spawn", {"tasks"}},
        {"agent_wait", {}},
        {"agent_resume", {}},
        {"agent_cancel", {}},
        {"agent_list", {}},
        {"agent_result", {"subids"}},
        {"agent_history", {"subid", "stype"}},
        {"conv_list", {}},
        {"conv_messages", {"conv_id"}},
        {"conv_roundlist", {}},
    };
}

// 取工具定义(找不到返回空指针)。
const agent::infra::ToolDef* findDef(const std::vector<agent::infra::ToolDef>& defs,
                                      const std::string& name) {
    for (const auto& d : defs) {
        if (d.name == name) return &d;
    }
    return nullptr;
}

// ---- 1. 工具数与名字 ----
void test_count_and_names() {
    std::cout << "-- 工具数与名字 --\n";
    const auto defs = toolDefs();
    check(defs.size() == 11, "toolDefs() 恰好 11 个工具", std::to_string(defs.size()));
    for (const auto& name : expectedNames()) {
        check(findDef(defs, name) != nullptr, "含工具 " + name);
    }
}

// ---- 2. 名字不重复 ----
void test_unique_names() {
    std::cout << "-- 工具名不重复 --\n";
    const auto defs = toolDefs();
    std::set<std::string> seen;
    int dup = 0;
    for (const auto& d : defs) {
        if (!seen.insert(d.name).second) ++dup;
    }
    check(dup == 0, "11 个工具名互不重复", std::to_string(dup));
}

// ---- 3. 每个工具有非空描述 ----
void test_descriptions() {
    std::cout << "-- 工具描述 --\n";
    const auto defs = toolDefs();
    for (const auto& d : defs) {
        check(d.description.size() >= 4, "描述 >= 4 字符: " + d.name,
              "len=" + std::to_string(d.description.size()));
    }
}

// ---- 4. schema 可被 json_mini 解析 ----
void test_schema_parses() {
    std::cout << "-- schema 可解析 --\n";
    const auto defs = toolDefs();
    for (const auto& d : defs) {
        bool ok = false;
        try {
            const json_mini::Value v = json_mini::parse(d.parameters_json);
            ok = v.isObject();
        } catch (const std::exception&) {
            ok = false;
        }
        check(ok, "schema 是合法 JSON 对象: " + d.name);
    }
}

// ---- 5. schema 的 properties 含规格参数名 ----
void test_schema_properties() {
    std::cout << "-- schema properties --\n";
    const auto defs = toolDefs();
    const auto params = expectedParams();
    for (const auto& name : expectedNames()) {
        const agent::infra::ToolDef* d = findDef(defs, name);
        if (!d) {
            check(false, "找不到工具 " + name);
            continue;
        }
        json_mini::Value v = json_mini::Value::makeObject();
        try {
            v = json_mini::parse(d->parameters_json);
        } catch (const std::exception&) {
            check(false, "schema 解析失败 " + name);
            continue;
        }
        const json_mini::Value* props = v.get("properties");
        check(props && props->isObject(), name + " 的 properties 是对象");
        if (!props) continue;
        for (const auto& p : params.at(name)) {
            check(props->get(p) != nullptr, name + " 的 properties 含 " + p);
        }
    }
}

// ---- 6. schema 的 required 含必填项 ----
void test_schema_required() {
    std::cout << "-- schema required --\n";
    const auto defs = toolDefs();
    const auto req = expectedRequired();
    for (const auto& name : expectedNames()) {
        const agent::infra::ToolDef* d = findDef(defs, name);
        if (!d) {
            check(false, "找不到工具 " + name);
            continue;
        }
        json_mini::Value v = json_mini::Value::makeObject();
        try {
            v = json_mini::parse(d->parameters_json);
        } catch (const std::exception&) {
            check(false, "schema 解析失败 " + name);
            continue;
        }
        const json_mini::Value* r = v.get("required");
        if (req.at(name).empty()) {
            check(r == nullptr || !r->isArray() || r->arr.empty(), name + " 无必填项");
            continue;
        }
        check(r && r->isArray(), name + " 的 required 是数组");
        if (!r || !r->isArray()) continue;
        for (const auto& need : req.at(name)) {
            bool found = false;
            for (const auto& item : r->arr) {
                if (item.asString() == need) found = true;
            }
            check(found, name + " 的 required 含 " + need);
        }
    }
}

// ---- 7. isSchedulerTool 对 11 个工具全部为真 ----
void test_is_scheduler_tool() {
    std::cout << "-- isSchedulerTool --\n";
    for (const auto& name : expectedNames()) {
        check(isSchedulerTool(name), name + " 是调度工具");
    }
    check(!isSchedulerTool("shell"), "shell 不是调度工具");
    check(!isSchedulerTool("file_read"), "file_read 不是调度工具");
    check(!isSchedulerTool(""), "空名不是调度工具");
}

// ---- 8. 调度工具清单与 toolDefs 一致 ----
void test_scheduler_names_match() {
    std::cout << "-- 调度工具清单一致 --\n";
    const auto& names = schedulerToolNames();
    check(names.size() == 11, "schedulerToolNames() 有 11 个", std::to_string(names.size()));
    const auto defs = toolDefs();
    for (const auto& name : names) {
        check(findDef(defs, name) != nullptr, "清单里的 " + name + " 有对应定义");
    }
}

// ---- 9. 派生类工具声明 spawns_subagent(血缘语义)----
void test_spawns_subagent_flags() {
    std::cout << "-- spawns_subagent 声明 --\n";
    const auto defs = toolDefs();
    // 🔴 这份「派生类工具」名单是**语义契约**：新增会派生子 Agent 的工具时要改这里。
    const std::vector<std::string> derived = {"agent_invoke", "agent_spawn", "agent_resume"};
    for (const std::string& name : derived) {
        const agent::infra::ToolDef* d = findDef(defs, name);
        check(d && d->spawns_subagent, name + " 声明 spawns_subagent（它派生子 Agent）");
    }
    for (const char* name : {"agent_wait", "agent_cancel", "agent_list", "agent_result",
                             "agent_history", "conv_list", "conv_messages", "conv_roundlist"}) {
        const agent::infra::ToolDef* d = findDef(defs, name);
        check(d && !d->spawns_subagent,
              std::string(name) + " 不声明 spawns_subagent（它不派生子 Agent）");
    }
    // 🔴 与产品层真源交叉校验：语义名单与 subAgentSpawnToolNames() 不一致 ⇒ 当场报红。
    const auto& truth = subAgentSpawnToolNames();
    check(truth.size() == derived.size() &&
              std::equal(derived.begin(), derived.end(), truth.begin()),
          "派生类工具名单与产品层真源一致", "语义=" + std::to_string(derived.size()) +
          " 真源=" + std::to_string(truth.size()));
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_tool_defs_test ====\n";
    test_count_and_names();
    test_unique_names();
    test_descriptions();
    test_schema_parses();
    test_schema_properties();
    test_schema_required();
    test_is_scheduler_tool();
    test_scheduler_names_match();
    test_spawns_subagent_flags();
    std::cout << "================================\n";
    std::cout << "== sub_agent_tool_defs: " << g_pass << "/" << (g_pass + g_fail) << " PASS ==\n";
    return g_fail;
}
