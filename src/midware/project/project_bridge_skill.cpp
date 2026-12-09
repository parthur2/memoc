// midware/project/project_bridge_skill.cpp —— 技能域桥命令（已装列表 / 卸载 / 搜索 / 安装）
#include "project_bridge_internal.h"

#include "../skill/skill_cli.h"
#include "../../agent/infra/skill/skill_store.h"
#include "../../agent/infra/skill/skill_slug.h"

#include <memory>
#include <string>
#include <vector>

namespace midware {

// skill_list {} —— 已装技能 + skillhub CLI 可用性。
std::string cmdSkillList(int reqId) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    const std::shared_ptr<const std::vector<agent::infra::skill::SkillEntry>> installed =
        store.snapshot();
    Value skills = arr();
    for (const agent::infra::skill::SkillEntry& e : *installed) {
        Value o = obj();
        o.obj["name"] = str(e.name);
        o.obj["slug"] = str(e.slug);
        o.obj["description"] = str(e.description);
        o.obj["emoji"] = str(e.emoji);
        o.obj["dir"] = str(e.dir);
        o.obj["rel"] = str(e.rel);
        skills.arr.push_back(o);
    }
    const std::string cli = skill::cliPath();
    Value o = obj();
    o.obj["skills"] = skills;
    o.obj["skills_dir"] = str(skill::skillsDir());
    o.obj["cli_available"] = boolean(!cli.empty());
    o.obj["cli_path"] = str(cli);
    return okRes(std::move(o), reqId);
}

// skill_remove { name } —— 卸载一个技能（连目录一起删）。
std::string cmdSkillRemove(const Value& a, int reqId) {
    const std::string name = getStr(a, "name");
    if (name.empty()) return errRes("skill_remove: 缺 name", reqId);
    std::string err;
    if (!skill::removeSkill(name, &err)) return errRes(err, reqId);
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["name"] = str(name);
    return okRes(std::move(o), reqId);
}

// skill_search { query } —— 调官方 skillhub CLI 搜索（--json 输出解析成结构化结果）。
std::string cmdSkillSearch(const Value& a, int reqId) {
    const std::string query = getStr(a, "query");
    if (query.empty()) return errRes("skill_search: 缺 query", reqId);
    std::vector<agent::infra::skill::StoreHit> hits;
    std::string raw;
    std::string err;
    const int rc = skill::searchStore(query, &hits, &raw, &err);
    if (rc < 0) return errRes(err.empty() ? "skill_search: 商店搜索失败" : err, reqId);
    Value results = arr();
    for (const auto& h : hits) {
        Value o = obj();
        o.obj["slug"] = str(h.slug);
        o.obj["name"] = str(h.name);
        o.obj["description"] = str(h.description);
        o.obj["version"] = str(h.version);
        o.obj["source"] = str(h.source);
        o.obj["ns"] = str(h.ns);
        results.arr.push_back(o);
    }
    Value o = obj();
    o.obj["ok"] = boolean(true);
    o.obj["exit_code"] = num(rc);
    o.obj["results"] = results;
    o.obj["output"] = str(raw);
    return okRes(std::move(o), reqId);
}

// skill_install { slug } —— 调官方 skillhub CLI 装到 memoc 的技能目录。
// slug 支持「名字」与「@命名空间/名字」两种形态（搜索结果给的就是后者）。
std::string cmdSkillInstall(const Value& a, int reqId) {
    const std::string slug = getStr(a, "slug");
    if (slug.empty()) return errRes("skill_install: 缺 slug", reqId);
    std::string out;
    std::string err;
    const int rc = skill::installSkill(slug, &out, &err);
    if (rc < 0) return errRes(err, reqId);
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    store.refresh();
    // 🔴 退出码不一定代表成败：CLI 最后一行 print 非 ASCII 会在中文 Windows 上崩（技能其实已装上）。
    //    以「技能目录里有没有它」为准，退出码只作参考。
    const auto parsed = agent::infra::skill::parseSlug(slug);
    const bool installed = store.find(parsed.name).has_value();
    Value o = obj();
    o.obj["ok"] = boolean(installed || rc == 0);
    o.obj["exit_code"] = num(rc);
    o.obj["installed"] = boolean(installed);
    o.obj["output"] = str(out);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
