// infra/skill/skill_slug.cpp —— 技能标识解析实现
#include "infra/skill/skill_slug.h"

namespace agent::infra::skill {

SkillSlug parseSlug(const std::string& slug) {
    SkillSlug out;
    const size_t slash = slug.find('/');
    if (slash == std::string::npos) {
        out.name = slug;
        return out;
    }
    out.ns = slug.substr(0, slash);
    out.name = slug.substr(slash + 1);
    if (!out.ns.empty() && out.ns.front() == '@') out.ns.erase(out.ns.begin());
    return out;
}

}  // namespace agent::infra::skill
