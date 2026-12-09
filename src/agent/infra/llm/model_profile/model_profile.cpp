// infra/llm/model_profile/model_profile.cpp —— 模型档案匹配（最长子串优先、大小写不敏感）。
#include "infra/llm/model_profile/model_profile.h"

#include "infra/llm/model_profile/profile_registry.h"

#include <cstddef>
#include <string>

namespace agent::infra::llm {
namespace {

// 小写化（ASCII 大小写）。
std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// 命中的登记行下标（未命中 ⇒ -1）：匹配子串越长越优先（版本粒度）。
int findRow(const std::string& lower_model) {
    int best = -1;
    std::size_t best_len = 0;
    for (std::size_t i = 0; i < kProfileRowCount; ++i) {
        const std::string key = lowerAscii(kProfileRows[i].match);
        if (key.empty()) continue;
        if (lower_model.find(key) == std::string::npos) continue;
        if (best < 0 || key.size() > best_len) {
            best = static_cast<int>(i);
            best_len = key.size();
        }
    }
    return best;
}

}  // namespace

ModelProfile modelProfileFor(std::string_view model) {
    const std::string lower_model = lowerAscii(model);
    const int idx = findRow(lower_model);
    if (idx < 0) {
        ModelProfile p;
        p.matched.clear();
        p.tool_protocol = kDefaultProtocol;
        p.native_tools = kDefaultNativeTools;
        return p;
    }
    const ProfileRow& row = kProfileRows[idx];
    ModelProfile p;
    p.matched = row.match;
    p.tool_protocol = row.protocol;
    p.native_tools = row.native_tools;
    return p;
}

}  // namespace agent::infra::llm
