// prompt/agent.cpp —— 多 Agent 配置加载（agent/*.yaml）
#include "infra/prompt/agent.h"
#include "support/include/support/yaml_mini.h"

#include <cstdio>
#include <fstream>
#include <sstream>

namespace agent {

AgentDef AgentDef::loadFromYaml(const std::string& path) {
    AgentDef d;
    std::ifstream f(path);
    if (!f) return d;
    std::stringstream ss;
    ss << f.rdbuf();
    // 🔴 解析诊断必须**报出来**（不能只解析不吭声）：yaml_mini 历史上遇到列表项缩进错位时
    //    会静默吞掉后续整个文档（后面的顶层键全没）⇒ 表现是「工具凭空不见了」，
    //    在外面完全看不出是 yaml 写错了。⇒ 这里把诊断打到 stderr，让它当场可见。
    yaml_mini_detail::Diag diag;
    YamlValue v = yaml_parse(ss.str(), &diag);
    if (!diag.message.empty()) {
        std::fprintf(stderr, "[agent_def] yaml 解析可疑 %s:%d：%s\n", path.c_str(), diag.lineno,
                     diag.message.c_str());
    }
    if (!v.isMap()) return d;

    if (const YamlValue* p = v.get("name")) d.name = p->strOr("");
    if (const YamlValue* p = v.get("prompt")) {
        if (p->isArray()) {
            for (const auto& e : p->arr) { std::string s = e.strOr(""); if (!s.empty()) d.prompt.push_back(s); }
        } else if (!p->isNull()) {
            std::string s = p->strOr("");
            if (!s.empty()) d.prompt.push_back(s);
        }
    }
    if (const YamlValue* p = v.get("allowed_tools"); p && p->isArray()) {
        for (const auto& e : p->arr) { std::string s = e.strOr(""); if (!s.empty()) d.allowed_tools.push_back(s); }
    }
    if (const YamlValue* p = v.get("resultsummary")) d.resultsummary = p->boolOr(false);
    if (const YamlValue* p = v.get("shell_no_result_commands"); p && p->isArray()) {
        for (const auto& e : p->arr) {
            std::string s = e.strOr("");
            if (!s.empty()) d.shell_no_result_commands.push_back(s);
        }
    }
    return d;
}

}  // namespace agent
