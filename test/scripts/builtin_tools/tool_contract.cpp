// tool_contract.cpp —— 全部 51 个工具（40 内置 + 11 产品层调度）的定义契约与可达性。
#include "tool_test_util.h"

#include "infra/entity/tool_def.h"
#include "infra/tool/toolsmanager/tool_desc_policy.h"
#include "infra/tool/toolsmanager/tool_registry.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_types.h"
#include "support/json_mini.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

using agent::infra::ToolDef;
using agent::infra::ToolResult;
using agent::infra::tool_registry::Entry;
using builtin_tools_test::check;
using builtin_tools_test::contains;
using builtin_tools_test::makeCall;
using builtin_tools_test::makeCtx;
using builtin_tools_test::metaOf;

/// 电脑控制工具名（24 个）—— 外部 sidecar 驱动的桌面 / 浏览器 / 脚本三族。
const std::vector<std::string>& computerNames() {
    static const std::vector<std::string> v = {
        "computer_capture", "computer_ocr", "computer_click", "computer_type", "computer_key",
        "computer_scroll", "computer_drag", "computer_move_mouse", "computer_wait",
        "computer_list_windows", "computer_find_window", "computer_window", "computer_ui_tree",
        "computer_ui_text", "computer_element", "computer_assert", "computer_list_screens", "computer_launch", "computer_process", "computer_clipboard",
        "computer_browser", "computer_isolation", "computer_sandbox", "computer_script"};
    return v;
}

/// 期望的工具名全集（40 内置 + 11 产品层）：漏注册/多注册/改名漂移都会被抓到。
const std::vector<std::string>& expectedNames() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> t = {
            "file_read", "file_write", "file_edit", "file_dir", "file_delete", "file_move", "shell", "sleep",
            "grep_search", "grep_read", "skill", "web_search",
            "proc_run", "proc_kill", "proc_status", "proc_list",
            "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
            "agent_list", "agent_result", "agent_history",
            "conv_list", "conv_messages", "conv_roundlist"};
        t.insert(t.end(), computerNames().begin(), computerNames().end());
        return t;
    }();
    return v;
}

/// 内置工具名（40 个）—— 产品层注册之前就该在注册表里。
const std::vector<std::string>& builtinNames() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> t = {
            "file_read", "file_write", "file_edit", "file_dir", "file_delete", "file_move", "shell", "sleep",
            "grep_search", "grep_read", "skill", "web_search",
            "proc_run", "proc_kill", "proc_status", "proc_list"};
        t.insert(t.end(), computerNames().begin(), computerNames().end());
        return t;
    }();
    return v;
}

/// 产品层调度工具名（11 个）。
const std::vector<std::string>& productNames() {
    static const std::vector<std::string> v = {
        "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
        "agent_list", "agent_result", "agent_history",
        "conv_list", "conv_messages", "conv_roundlist"};
    return v;
}

/// 集合差集的可读文本（want 里有而 got 里没有的）。
std::string missingText(const std::set<std::string>& want, const std::set<std::string>& got) {
    std::string out;
    for (const std::string& n : want) {
        if (got.count(n)) continue;
        if (!out.empty()) out += ",";
        out += n;
    }
    return out;
}

/// schema 里的参数名集合。
std::set<std::string> propNames(const json_mini::Value& schema) {
    std::set<std::string> out;
    const json_mini::Value* props = schema.get("properties");
    if (!props) return out;
    for (const auto& kv : props->obj) out.insert(kv.first);
    return out;
}

/// 一条工具定义是否合规（名字/说明/schema/properties/required）。
std::string defViolation(const ToolDef& t) {
    if (t.name.empty()) return "工具名为空";
    for (char c : t.name) {
        const bool good = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!good) return "工具名含非法字符: " + t.name;
    }
    if (t.description.size() < 4) return t.name + " 的说明为空或过短";
    json_mini::Value schema;
    try {
        schema = json_mini::parse(t.parameters_json);
    } catch (const std::exception& e) {
        return t.name + " 的 schema 不是合法 JSON: " + e.what();
    }
    if (!schema.isObject()) return t.name + " 的 schema 根不是对象";
    const json_mini::Value* props = schema.get("properties");
    if (!props || !props->isObject()) return t.name + " 的 schema 缺 properties";
    for (const auto& kv : props->obj) {
        if (!kv.second.get("type")) return t.name + " 的参数 " + kv.first + " 缺 type";
    }
    const std::set<std::string> names = propNames(schema);
    const json_mini::Value* req = schema.get("required");
    if (req && !req->isArray()) return t.name + " 的 required 不是数组";
    if (!req) return std::string();
    for (const auto& item : req->arr) {
        if (item.type != json_mini::Value::String) return t.name + " 的 required 里有非字符串项";
        if (!names.count(item.str)) return t.name + " 的 required 项不在 properties: " + item.str;
    }
    return std::string();
}

/// 字段路径（target_path / note_path）的第一段是否在参数集合里。
std::string pathViolation(const std::string& path, const std::set<std::string>& names) {
    if (path.empty()) return std::string();
    const std::size_t cut = path.find_first_of(".[]");
    const std::string head = path.substr(0, cut);
    if (!names.count(head)) return "字段路径指向不存在的参数: " + path;
    return std::string();
}

/// 把产品层的 11 个调度工具注册进注册表（等价 registerSubAgentTools，但不依赖 Infra::init）。
void registerProductTools() {
    auto& mgr = agent::infra::ToolsManager::instance();
    for (const ToolDef& t : agent::product::subagent::toolDefs()) {
        mgr.registerExecutor(t.name, &agent::product::subagent::run);
        agent::infra::ToolsManager::addBuiltinTool(t);
    }
}

/// 工具名全集：51 个、不重不漏。
void testToolSet(const std::vector<ToolDef>& all) {
    std::set<std::string> got;
    for (const ToolDef& t : all) got.insert(t.name);
    check(got.size() == all.size(), "工具名没有重复",
          "defs=" + std::to_string(all.size()) + " unique=" + std::to_string(got.size()));
    const std::set<std::string> want(expectedNames().begin(), expectedNames().end());
    check(want == got, "工具名全集与期望一致（40 内置 + 11 产品层）",
          "缺=" + missingText(want, got) + " 多=" + missingText(got, want));
}

/// 逐条检查 51 个工具的定义合规性。
void testDefContracts(const std::vector<ToolDef>& all) {
    int bad = 0;
    std::string first;
    for (const ToolDef& t : all) {
        const std::string why = defViolation(t);
        if (why.empty()) continue;
        if (bad == 0) first = why;
        ++bad;
    }
    check(bad == 0, "全部工具的定义合规（名字/说明/schema/properties/required）",
          bad == 0 ? "" : first + "（共 " + std::to_string(bad) + " 条不合规）");
}

/// 卡头字段路径（target_path / note_path）必须指向真实存在的参数。
void testPathContracts(const std::vector<ToolDef>& all) {
    int bad = 0;
    std::string first;
    for (const ToolDef& t : all) {
        json_mini::Value schema;
        try {
            schema = json_mini::parse(t.parameters_json);
        } catch (...) {
            continue;
        }
        const std::set<std::string> names = propNames(schema);
        const std::string why = pathViolation(t.target_path, names);
        const std::string why2 = pathViolation(t.note_path, names);
        if (!why.empty() || !why2.empty()) {
            if (bad == 0) first = t.name + ": " + (why.empty() ? why2 : why);
            ++bad;
        }
    }
    check(bad == 0, "卡头/悬浮框字段路径指向真实参数",
          bad == 0 ? "" : first + "（共 " + std::to_string(bad) + " 条）");
}

/// 派生类工具（会派生子 Agent 的）才允许 spawns_subagent=true。
/// 🔴 名单不写死在这里：取产品层真源（subAgentSpawnToolNames）⇒ 新增派生工具不会让本闸门假红。
void testSpawnsSubagent(const std::vector<ToolDef>& all) {
    const auto& derived = agent::product::subagent::subAgentSpawnToolNames();
    int bad = 0;
    std::string first;
    for (const ToolDef& t : all) {
        const bool want = std::find(derived.begin(), derived.end(), t.name) != derived.end();
        if (t.spawns_subagent == want) continue;
        if (bad == 0) first = t.name;
        ++bad;
    }
    check(bad == 0, "spawns_subagent 只由派生类工具声明（名单取产品层真源）",
          bad == 0 ? "" : first + "（共 " + std::to_string(bad) + " 条）");
    std::string missing;
    for (const std::string& n : derived) {
        bool found = false;
        for (const ToolDef& t : all) {
            if (t.name == n) { found = true; break; }
        }
        if (!found) { if (!missing.empty()) missing += ","; missing += n; }
    }
    check(missing.empty(), "派生类工具名单里的工具都真实存在",
          missing.empty() ? "" : "名单里有注册表里没有的: " + missing);
}

/// 真跑一次生产说明策略：51 条全过、没被剔除。
void testDescPolicy(const std::vector<ToolDef>& all) {
    agent::infra::ToolDescPolicy policy;
    const agent::infra::ToolDescResult res = agent::infra::applyToolDescPolicy(all, policy);
    check(res.violations.empty(), "全部工具通过生产说明策略",
          res.violations.empty() ? "" : res.violations.front().reason);
    check(res.tools.size() == all.size(), "说明策略没有剔除任何工具",
          "kept=" + std::to_string(res.tools.size()));
    check(!res.has_error, "说明策略没有触发 error");
}

/// 注册表可达性：40 内置 + 11 产品层都有执行器，且 builtin 标记分组正确。
void testRegistryReachability() {
    int bad = 0;
    std::string first;
    for (const std::string& n : builtinNames()) {
        Entry e;
        if (!agent::infra::tool_registry::find(n, &e) || !e.exec || !e.builtin) {
            if (bad == 0) first = n;
            ++bad;
        }
    }
    check(bad == 0, "40 个内置工具都注册了执行器且 builtin=true",
          bad == 0 ? "" : first + "（共 " + std::to_string(bad) + " 条）");
    int bad2 = 0;
    std::string first2;
    for (const std::string& n : productNames()) {
        Entry e;
        if (!agent::infra::tool_registry::find(n, &e) || !e.exec || e.builtin) {
            if (bad2 == 0) first2 = n;
            ++bad2;
        }
    }
    check(bad2 == 0, "11 个产品层工具都注册了执行器且 builtin=false（防递归闸）",
          bad2 == 0 ? "" : first2 + "（共 " + std::to_string(bad2) + " 条）");
}

/// 分发可达性：按名调用能落到工具本体（而不是 "unknown builtin"）。
void testDispatchReachable(const agent::infra::AgentContext& ctx) {
    auto& mgr = agent::infra::ToolsManager::instance();
    const ToolResult r = mgr.call(ctx, "file_read", makeCall("file_read", "{\"path\":\"no_such.txt\"}"));
    check(!contains(r.error, "unknown builtin"), "file_read 按名分发到位", r.error);
    check(contains(r.error, "open failed"), "file_read 分发后真的执行了（回的是工具自己的错）", r.error);
    const ToolResult s = mgr.call(ctx, "shell", makeCall("shell", "{}"));
    check(!contains(s.error, "unknown builtin"), "shell 按名分发到位", s.error);
    check(s.error == "cmd empty", "shell 分发后真的执行了（缺参是它自己的错）", s.error);
}

/// 会话闸门：内置工具不受会话成员资格限制；产品层工具不在会话里 ⇒ 不许执行。
void testSessionGate(const agent::infra::AgentContext& base_ctx) {
    auto& mgr = agent::infra::ToolsManager::instance();
    agent::infra::AgentContext ctx = base_ctx;
    ctx.session_id = "gate_session";
    mgr.setBaseline(ctx.session_id, std::vector<ToolDef>(), {});
    const ToolResult r = mgr.call(ctx, "file_read", makeCall("file_read", "{\"path\":\"no_such.txt\"}"));
    check(!contains(r.error, "unknown builtin"), "内置工具不在会话里也照样执行", r.error);
    const ToolResult p = mgr.call(ctx, "agent_list", makeCall("agent_list", "{}"));
    check(!p.ok, "产品层工具不在会话里 ⇒ 拒绝执行", p.error);
    check(!contains(p.output, "\"ok\":true"), "产品层工具没被执行（没有成功信封）", p.output);
    mgr.clearSession(ctx.session_id);
}

}  // namespace

namespace builtin_tools_test {

/// 跑「全部工具的定义契约 + 可达性」这一组。
void runContractSuite() {
    const std::vector<ToolDef> builtin = agent::infra::builtinToolBaseline();
    registerProductTools();
    std::vector<ToolDef> all = builtin;
    for (const ToolDef& t : agent::product::subagent::toolDefs()) all.push_back(t);
    check(builtin.size() == 40, "内置基线恰好 40 个工具",
          "n=" + std::to_string(builtin.size()));
    check(all.size() == 51, "全部工具恰好 51 个（40 内置 + 11 产品层）",
          "n=" + std::to_string(all.size()));
    testToolSet(all);
    testDefContracts(all);
    testPathContracts(all);
    testSpawnsSubagent(all);
    testDescPolicy(all);
    testRegistryReachability();
    const agent::infra::AgentContext ctx = makeCtx(std::filesystem::temp_directory_path().string());
    testDispatchReachable(ctx);
    testSessionGate(ctx);
}

}  // namespace builtin_tools_test
