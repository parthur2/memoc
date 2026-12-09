// midware/skill/skill_cli.h —— skillhub CLI 调用（搜 / 装）+ 技能目录定位
#pragma once

#include "../../agent/infra/skill/skill_search.h"

#include <string>
#include <vector>

namespace midware::skill {

/// 技能根目录（<storageRoot>/skills）。
std::string skillsDir();

/// skillhub CLI 入口路径（~/.local/bin/skillhub 优先，其次 ~/.skillhub/skills_store_cli.py）；没有 ⇒ 空串。
std::string cliPath();

/// 调 skillhub CLI（search / install …）；返回退出码（-1 = 没跑起来），输出进 out，失败原因进 err。
int runCli(const std::vector<std::string>& args, std::string* out, std::string* err);

/// 搜商店：走官方 CLI 的 `search --json` 并解析成结构化列表。
/// 返回值 = CLI 退出码（-1 = 没跑起来）；解析不出结构 ⇒ hits 为空、raw 里带原始文本（调用方退回文本展示）。
int searchStore(const std::string& query, std::vector<agent::infra::skill::StoreHit>* hits,
                std::string* raw, std::string* err);

/// 装一个技能到 memoc 技能目录；slug 可写「名字」或「@命名空间/名字」（搜索结果就是这个形态）。
/// 带命名空间时补 --namespace（否则 CLI 落到默认源，装的不是同一个包）；返回退出码（-1 = 没跑起来）。
int installSkill(const std::string& slug, std::string* out, std::string* err);

/// 删掉一个已装技能目录；没有该技能返回 false。
bool removeSkill(const std::string& name, std::string* err);

}  // namespace midware::skill
