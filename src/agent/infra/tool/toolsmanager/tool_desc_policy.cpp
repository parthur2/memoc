// tool/toolsmanager/tool_desc_policy.cpp —— 工具说明强制策略实现
#include "infra/tool/toolsmanager/tool_desc_policy.h"

#include <cstddef>

namespace agent::infra {

namespace {

// 说明长度按 **UTF-8 字符数** 算（一个汉字算 1 个），不是字节数 ——
// 按字节算的话「读文件」只有 6 字节，会被误判成「过短」。
std::size_t charCount(const std::string& s) {
    std::size_t n = 0;
    for (unsigned char c : s) {
        // 续字节不计数
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

}  // namespace

ToolDescResult applyToolDescPolicy(const std::vector<ToolDef>& tools,
                                    const ToolDescPolicy& policy) {
    ToolDescResult res;
    // 检查关闭：工具原样返回（不记违规）
    if (!policy.required) {
        res.tools = tools;
        return res;
    }
    const int min_len = policy.min_len > 0 ? policy.min_len : 0;
    res.tools.reserve(tools.size());
    for (const auto& t : tools) {
        const std::size_t len = charCount(t.description);
        std::string reason;
        if (t.description.empty()) {
            reason = "说明为空";
        } else if (len < static_cast<std::size_t>(min_len)) {
            reason = "说明过短（" + std::to_string(len) + " 字符 < " +
                     std::to_string(min_len) + "）";
        }
        if (reason.empty()) {
            res.tools.push_back(t);
            continue;
        }
        res.violations.push_back(ToolDescViolation{t.name, reason});
        switch (policy.action) {
            case ToolDescAction::Skip:
                // 不装配（模型看不到这个工具）
                break;
            case ToolDescAction::Error:
                res.has_error = true;
                res.tools.push_back(t);
                break;
            case ToolDescAction::Warn: {
                ToolDef w = t;
                w.description = t.name + "（未提供说明）";
                res.tools.push_back(w);
                break;
            }
        }
    }
    return res;
}

}  // namespace agent::infra
