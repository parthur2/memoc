// infra/prompt/message_text.cpp —— 上下文文本拼装实现
#include "infra/prompt/message_text.h"

#include <cstdlib>
#include <string>

namespace agent::infra {

namespace {

// 上下文文本的标签（用户 2026-10-25 定的结构：用户消息段 + 轮次段）。
constexpr char kHistoryOpen[]    = "<history comment=用户的历史对话信息>";
constexpr char kHistoryClose[]   = "</history>";
constexpr char kRoundListOpen[]  = "<roundlist comment=历史轮次记录>";
constexpr char kRoundListClose[] = "</roundlist>";

// 去掉正文末尾的换行（标签闭合前不留空行）。
std::string rtrimNewlines(const std::string& s) {
    size_t end = s.size();
    while (end > 0 && (s[end - 1] == '\n' || s[end - 1] == '\r')) --end;
    return s.substr(0, end);
}

// 消息编号：库里的行号（messagelist.id）；没落库 ⇒ 用它在消息流里的序号。
std::string msgId(const Message& m, size_t seq) {
    if (m.message_id > 0) return std::to_string(m.message_id);
    return std::to_string(seq);
}

// 正文按行加前缀后追加（多行正文逐行缩进；空正文不产出空行）。
void appendIndented(std::string& out, const std::string& prefix, const std::string& body) {
    if (body.empty()) return;
    size_t start = 0;
    while (true) {
        const size_t nl = body.find('\n', start);
        const size_t end = (nl == std::string::npos) ? body.size() : nl;
        out += prefix;
        out += body.substr(start, end - start);
        out += "\n";
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
}

// 用户消息 → "<msg id=N>…</msg>"（当前那条带 comment=用户消息）。
std::string renderUserMsg(const Message& m, size_t seq, bool current) {
    std::string out = "<msg id=" + msgId(m, seq);
    if (current) out += " comment=用户消息";
    out += ">" + rtrimNewlines(m.content) + "</msg>";
    return out;
}

}  // namespace

bool isCompressedBlock(const Message& m) {
    const std::string tag = kCompressedTag;
    return m.content.size() >= tag.size() && m.content.compare(0, tag.size(), tag) == 0;
}

CompressedRange parseCompressedRange(const std::string& content) {
    CompressedRange r;
    const std::string tag = kCompressedTag;
    if (content.size() < tag.size() || content.compare(0, tag.size(), tag) != 0) return r;
    const size_t eol = content.find('\n');
    const std::string head = (eol == std::string::npos) ? content : content.substr(0, eol);
    const size_t at = head.find("id=");
    if (at == std::string::npos) return r;
    const size_t p = at + 3;
    const size_t dash = head.find('-', p);
    if (dash == std::string::npos) return r;
    r.first = static_cast<size_t>(std::strtoul(head.substr(p, dash - p).c_str(), nullptr, 10));
    r.last = static_cast<size_t>(std::strtoul(head.substr(dash + 1).c_str(), nullptr, 10));
    if (r.first == 0 || r.last < r.first) return r;
    r.valid = true;
    return r;
}

std::string makeCompressedBlock(size_t first_id, size_t last_id, const std::string& summary) {
    std::string out = kCompressedTag;
    out += "id=" + std::to_string(first_id) + "-" + std::to_string(last_id) + ">\n";
    out += summary;
    if (summary.empty() || summary.back() != '\n') out += "\n";
    out += "</compressed>\n";
    return out;
}

size_t currentUserIndex(const std::vector<Message>& msgs) {
    for (size_t i = msgs.size(); i-- > 0;) {
        if (msgs[i].role != MessageRole::User) continue;
        if (isCompressedBlock(msgs[i])) continue;
        return i;
    }
    return static_cast<size_t>(-1);
}

std::vector<ContextBlock> splitContextBlocks(const std::vector<Message>& msgs) {
    std::vector<ContextBlock> out;
    size_t id = 1;
    size_t i = 0;
    while (i < msgs.size()) {
        if (msgs[i].role == MessageRole::System) { ++i; continue; }
        ContextBlock b;
        b.begin = i;
        if (isCompressedBlock(msgs[i])) {
            // 压缩块覆盖的轮也算在编号里 ⇒ 后续轮的 id 接着往下排（跨压缩不断号）。
            b.kind = ContextBlock::KindCompressed;
            b.end = i + 1;
            const CompressedRange r = parseCompressedRange(msgs[i].content);
            b.id = r.valid ? r.last : id;
            out.push_back(b);
            id = b.id + 1;
            ++i;
            continue;
        }
        if (msgs[i].role == MessageRole::User) {
            // 用户消息独立成段 —— 不归任何轮（压轮时用户的当前需求不会被压掉）。
            b.kind = ContextBlock::KindUser;
            b.end = i + 1;
            out.push_back(b);
            ++i;
            continue;
        }
        // 一轮：一条 assistant + 其后跟随的 tool 消息。
        b.kind = ContextBlock::KindRound;
        b.id = id;
        size_t j = i + 1;
        while (j < msgs.size() && msgs[j].role == MessageRole::Tool) ++j;
        b.end = j;
        out.push_back(b);
        ++id;
        i = j;
    }
    return out;
}

namespace {

// 轮次段：每轮 <round id=N> 里放 assistant 正文与 tool 信封。
std::string renderRounds(const std::vector<Message>& msgs,
                          const std::vector<ContextBlock>& blocks) {
    std::string out;
    for (const auto& b : blocks) {
        if (b.kind == ContextBlock::KindCompressed) {
            out += rtrimNewlines(msgs[b.begin].content);
            out += "\n";
            continue;
        }
        if (b.kind != ContextBlock::KindRound) continue;
        out += "<round id=" + std::to_string(b.id) + ">\n";
        for (size_t i = b.begin; i < b.end; ++i) {
            const Message& m = msgs[i];
            if (m.role == MessageRole::Assistant) {
                out += "\t<assistant comment=正文>" + rtrimNewlines(m.content) +
                       "</assistant>\n";
            } else if (m.role == MessageRole::Tool) {
                out += "\t<tool comment=工具调用 >\n";
                appendIndented(out, "\t\t", m.content);
                out += "\t</tool>\n";
            }
        }
        out += "</round>\n";
    }
    return out;
}

}  // namespace

std::string renderContextText(const std::vector<Message>& msgs) {
    const size_t cur = currentUserIndex(msgs);
    const std::vector<ContextBlock> blocks = splitContextBlocks(msgs);
    std::string hist;
    std::string cur_msg;
    for (const auto& b : blocks) {
        if (b.kind != ContextBlock::KindUser) continue;
        const std::string one = renderUserMsg(msgs[b.begin], b.begin + 1, b.begin == cur);
        if (b.begin == cur) cur_msg = one;
        else hist += "\t" + one + "\n";
    }
    std::string out;
    if (!hist.empty()) {
        out += kHistoryOpen;
        out += "\n";
        out += hist;
        out += kHistoryClose;
        out += "\n";
    }
    if (!cur_msg.empty()) {
        out += cur_msg;
        out += "\n";
    }
    const std::string rounds = renderRounds(msgs, blocks);
    if (!rounds.empty()) {
        if (!out.empty()) out += "\n";
        out += kRoundListOpen;
        out += "\n";
        out += rounds;
        out += kRoundListClose;
        out += "\n";
    }
    return out;
}

std::string buildContextText(const std::vector<Message>& msgs) {
    return renderContextText(msgs);
}

}  // namespace agent::infra
