// infra/skill/skill_slug.h —— 技能标识（slug）解析：@命名空间/名字 形态
#pragma once

#include <string>

namespace agent::infra::skill {

/// 一个技能标识拆成的两部分。
struct SkillSlug {
    std::string name;  // 技能名（不含命名空间）
    std::string ns;    // 命名空间（空 = 未指定，走 CLI 默认源）
};

/// 拆技能标识：可写「名字」或「@命名空间/名字」（skillhub 搜索结果就是这个形态）。
/// 带命名空间时必须传给 CLI 的 --namespace，否则装到的是默认源的同名包。
SkillSlug parseSlug(const std::string& slug);

}  // namespace agent::infra::skill
