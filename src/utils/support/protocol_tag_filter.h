// utils/support/protocol_tag_filter.h —— 协议标签过滤(通用能力,不绑定具体业务标签名)
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace memoc::util {

// 把 <tag>…</tag> 形式的协议标签从文本里剔掉,只留内容。
// 标签名白名单由调用方给(utils 层不绑定业务协议名)。
// 跨 chunk 安全:标签被拆到多段 delta 时,残片会留在缓冲里等下一段补全,不会漏出到流式输出。
class ProtocolTagFilter {
public:
    explicit ProtocolTagFilter(std::vector<std::string> tag_names);

    // 输入一段 delta,返回应继续输出的文本(可能为空串 = 整段被过滤)。
    std::string feed(const std::string& delta);

    // 收口:吐出缓冲里剩余的原文(不构成完整标签的部分),并清空缓冲。
    std::string flush();

private:
    // 该标签(<tag …> / </tag>)是否命中白名单。
    bool isProtocolTag(std::string_view tag) const;
    // 剩余文本是否可能是某白名单标签的前缀(等下一段补全)。
    bool maybeTagPrefix(std::string_view rest) const;

    std::vector<std::string> tags_;
    std::string buf_;
};

// 一次性剥除协议标签(白名单 tag_names),只留内容。
std::string stripProtocolTags(std::string_view text, const std::vector<std::string>& tag_names);

// 一次性抽取协议块内容:取首个 <tag>…</tag> 的正文(没有则空串)。
std::string extractProtocolBlock(std::string_view text, std::string_view tag);

}  // namespace memoc::util
