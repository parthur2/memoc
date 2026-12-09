// skill_search.h —— 官方 skillhub 商店搜索结果（CLI 的 search --json 输出 → 结构化条目）
#pragma once

#include <string>
#include <vector>

namespace agent::infra::skill {

/// 商店里的一条技能（来自官方 CLI 的 search --json 输出）。
struct StoreHit {
    std::string slug;        // @命名空间/名字（安装时用它，避免落到默认源）
    std::string name;        // 展示名
    std::string description; // 描述
    std::string version;     // 版本
    std::string source;      // 来源类型（community / 企业源）
    std::string ns;        // 命名空间 handle（如 clawhub_xejrax）= 商店侧分类维度
};

/// 解析官方 CLI 的 search --json 输出；成功返回 true 并填 hits（slug 为空的条目丢弃）。
/// 不是合法 JSON 或没有 results ⇒ 返回 false（调用方退回原始文本展示，不猜结构）。
bool parseStoreHits(const std::string& json, std::vector<StoreHit>* hits);

}  // namespace agent::infra::skill
