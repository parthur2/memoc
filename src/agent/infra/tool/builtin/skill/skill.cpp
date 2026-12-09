// builtin/skill/skill.cpp —— 内置技能工具（skill）：按名字加载 SKILL.md 全文
#include "infra/tool/builtin/skill/skill.h"

#include "infra/skill/skill_store.h"
#include "support/json_mini.h"
#include "support/text_util.h"

namespace agent::infra::builtin::skill {

namespace {

/// 技能正文上限（超出截断，避免一次灌爆上下文）。
constexpr size_t kMaxSkillChars = 60000;

/// 取字符串参数；没有该键返回空串。
std::string argStr(const json_mini::Value& args, const char* key) {
    const json_mini::Value* v = args.get(key);
    return v ? v->asString() : std::string();
}

}  // namespace

std::vector<ToolDef> defs() {
    return {
        {"skill",
         "加载一个已安装技能的完整说明（SKILL.md 正文）。"
         "系统提示里的「已安装技能」清单只给名字和一句话说明，"
         "要照技能做事时先用这个工具取全文，再按正文里的步骤执行；"
         "name 必须是清单里的技能名。",
         R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})"},
    };
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    ToolResult r;
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        r.ok = false;
        r.error = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return r;
    }
    const std::string name = argStr(args, "name");
    if (name.empty()) {
        r.ok = false;
        r.error = "skill 需要 name 参数（技能名）";
        return r;
    }
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    std::string text = store.readSkill(name);
    if (text.empty()) {
        r.ok = false;
        r.error = "没有这个技能：" + name + "（已安装：" + store.namesText() + "）";
        return r;
    }
    if (text.size() > kMaxSkillChars) {
        text = memoc::util::utf8Truncate(text, kMaxSkillChars) + "\n\n（技能正文过长，已截断）";
    }
    r.ok = true;
    r.output = text;
    return r;
}

}  // namespace agent::infra::builtin::skill
