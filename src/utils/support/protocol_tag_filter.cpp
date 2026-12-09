// utils/support/protocol_tag_filter.cpp —— 协议标签过滤实现(零依赖)
#include "support/protocol_tag_filter.h"

#include <cctype>

namespace memoc::util {

namespace {

std::string toLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

// 取标签名:'<' 之后到 空白 / '>' / '/' 之前的部分(开标签去尾 '/',闭标签去首 '/')。
// 不是标签形态(如 "< 2 and 3 >")→ 空串。
std::string tagNameOf(std::string_view tag) {
    if (tag.size() < 3 || tag.front() != '<' || tag.back() != '>') return std::string();
    std::size_t i = 1;
    if (i < tag.size() && tag[i] == '/') ++i;
    const std::size_t s = i;
    while (i < tag.size()) {
        const char c = tag[i];
        if (c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
        ++i;
    }
    if (i == s) return std::string();
    return toLower(std::string(tag.substr(s, i - s)));
}

}  // namespace

ProtocolTagFilter::ProtocolTagFilter(std::vector<std::string> tag_names) {
    tags_.reserve(tag_names.size());
    for (auto& t : tag_names) tags_.push_back(toLower(std::move(t)));
}

bool ProtocolTagFilter::isProtocolTag(std::string_view tag) const {
    const std::string name = tagNameOf(tag);
    if (name.empty()) return false;
    for (const auto& t : tags_) {
        if (t == name) return true;
    }
    return false;
}

bool ProtocolTagFilter::maybeTagPrefix(std::string_view rest) const {
    // rest 以 '<' 开头:判断其后是否是某白名单标签名的前缀(还没写完,等下一段补全)。
    // 🔴 2026-10-28 修（真 LLM 实测抓到）：判据漏了**闭标签**的这几种形态 ——
    //   ① rest 恰好是 "<"（标签还没写出第一个字符）；
    //   ② s 恰好等于标签名（闭标签 "</resultsummary" 去掉 '/' 就是 "resultsummary"）；
    //   ③ s 为空（rest 形如 "</"）。
    //   旧判据这三种都判「不是前缀」⇒ 直接把 '<' 吐出去 ⇒ 整个闭标签
    //   "</resultsummary>" 原样漏进气泡（2026-10-28 MiMo 实测：模型吐了完整块，
    //   stdout 末尾仍残留 '</resultsummary>'）。
    //   ⚠️ 不会吞正文：判定为前缀时残片留在 buf_ 等下一段重新解析；
    //      确实不是标签就照常输出（flush 也会吐出残留的 '<'）。
    if (rest.size() < 2) return true;
    std::string s(rest.substr(1));
    if (!s.empty() && s[0] == '/') s.erase(0, 1);
    s = toLower(std::move(s));
    if (s.empty()) return true;
    for (const auto& t : tags_) {
        if (s.size() <= t.size() && t.compare(0, s.size(), s) == 0) return true;
    }
    return false;
}

std::string ProtocolTagFilter::feed(const std::string& delta) {
    buf_ += delta;
    std::string out;
    std::size_t pos = 0;
    while (pos < buf_.size()) {
        const std::size_t lt = buf_.find('<', pos);
        if (lt == std::string::npos) {
            out.append(buf_, pos, std::string::npos);
            pos = buf_.size();
            break;
        }
        out.append(buf_, pos, lt - pos);
        const std::size_t gt = buf_.find('>', lt);
        if (gt == std::string::npos) {
            // 没有 '>':可能是跨段的标签,也可能只是正文里的 '<'。
            if (maybeTagPrefix(std::string_view(buf_).substr(lt))) {
                pos = lt;
                break;
            }
            out.push_back('<');
            pos = lt + 1;
            continue;
        }
        const std::string_view tag(buf_.data() + lt, gt - lt + 1);
        if (isProtocolTag(tag)) {
            pos = gt + 1;
            continue;
        }
        out.push_back('<');
        pos = lt + 1;
    }
    buf_.erase(0, pos);
    return out;
}

std::string ProtocolTagFilter::flush() {
    std::string out;
    out.swap(buf_);
    return out;
}

std::string stripProtocolTags(std::string_view text, const std::vector<std::string>& tag_names) {
    ProtocolTagFilter f(tag_names);
    std::string out = f.feed(std::string(text));
    out += f.flush();
    return out;
}

std::string extractProtocolBlock(std::string_view text, std::string_view tag) {
    const std::string open = "<" + std::string(tag) + ">";
    const std::string close = "</" + std::string(tag) + ">";
    const std::size_t s = text.find(open);
    if (s == std::string_view::npos) return std::string();
    const std::size_t b = s + open.size();
    const std::size_t e = text.find(close, b);
    if (e == std::string_view::npos) return std::string();
    return std::string(text.substr(b, e - b));
}

}  // namespace memoc::util
