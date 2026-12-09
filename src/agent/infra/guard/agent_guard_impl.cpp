// guard/agent_guard.cpp —— 循环检测守卫实现（含 MD5）
#include "infra/guard/agent_guard_impl.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_set>

namespace agent::infra::detail {

namespace {

struct MD5Ctx {
    std::uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
    std::uint64_t len = 0;
    std::uint8_t buf[64] = {0};
    int buflen = 0;

    static std::uint32_t rotl(std::uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
    static void ff(std::uint32_t& a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                   std::uint32_t x, int s, std::uint32_t ac) {
        a += (b & c) | (~b & d); a += x + ac; a = rotl(a, s); a += b;
    }
    static void gg(std::uint32_t& a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                   std::uint32_t x, int s, std::uint32_t ac) {
        a += (b & d) | (c & ~d); a += x + ac; a = rotl(a, s); a += b;
    }
    static void hh(std::uint32_t& a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                   std::uint32_t x, int s, std::uint32_t ac) {
        a += b ^ c ^ d; a += x + ac; a = rotl(a, s); a += b;
    }
    static void ii(std::uint32_t& a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                   std::uint32_t x, int s, std::uint32_t ac) {
        a += c ^ (b | ~d); a += x + ac; a = rotl(a, s); a += b;
    }

    void process(const std::uint8_t* p, int n) {
        static const std::uint32_t K[64] = {
            0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
            0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
            0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
            0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
            0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
            0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
            0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
            0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
        int i = 0;
        for (; i + 64 <= n; i += 64) {
            std::uint32_t M[16];
            for (int j = 0; j < 16; ++j)
                M[j] = (std::uint32_t)p[i + j * 4] | ((std::uint32_t)p[i + j * 4 + 1] << 8)
                       | ((std::uint32_t)p[i + j * 4 + 2] << 16) | ((std::uint32_t)p[i + j * 4 + 3] << 24);
            std::uint32_t a0 = a, b0 = b, c0 = c, d0 = d;
            int S[] = {7,12,17,22, 5,9,14,20, 4,11,16,23, 6,10,15,21};
            for (int r = 0; r < 64; ++r) {
                if (r < 16) ff(a, b, c, d, M[(r) % 16], S[r % 4], K[r]);
                else if (r < 32) gg(a, b, c, d, M[(5 * r + 1) % 16], S[4 + (r % 4)], K[r]);
                else if (r < 48) hh(a, b, c, d, M[(3 * r + 5) % 16], S[8 + (r % 4)], K[r]);
                else ii(a, b, c, d, M[(7 * r) % 16], S[12 + (r % 4)], K[r]);
                std::uint32_t t = d; d = c; c = b; b = a; a = t;
            }
            a += a0; b += b0; c += c0; d += d0;
        }
    }

    void update(const std::uint8_t* data, std::size_t n) {
        len += n;
        while (n > 0) {
            int take = (int)n < 64 - buflen ? (int)n : 64 - buflen;
            for (int k = 0; k < take; ++k) buf[buflen + k] = data[k];
            buflen += take; data += take; n -= take;
            if (buflen == 64) { process(buf, 64); buflen = 0; }
        }
    }

        // 填充 + 长度
    std::string hex() {
        std::uint64_t bitlen = len * 8;
        std::uint8_t pad = 0x80;
        update(&pad, 1);
        while (buflen != 56) { std::uint8_t z = 0; update(&z, 1); }
        std::uint8_t lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = (std::uint8_t)(bitlen >> (8 * i));
        update(lenb, 8);
        std::uint32_t words[4] = {a, b, c, d};
        const char* hext = "0123456789abcdef";
        std::string out;
        out.reserve(32);
        for (int w = 0; w < 4; ++w) {
            for (int byte = 0; byte < 4; ++byte) {
                std::uint8_t b = (std::uint8_t)(words[w] >> (8 * byte));
                out += hext[b >> 4]; out += hext[b & 0xf];
            }
        }
        return out;
    }
};

} // namespace

std::string AgentGuard::fingerprintOf(const std::string& name,
                                      const std::vector<std::string>& params) {
    std::string data = name;
    for (const auto& p : params) { data += '\n'; data += p; }
    MD5Ctx c;
    c.update(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    return c.hex();
}

// ===================== 构造 =====================
AgentGuard::AgentGuard(GuardConfig cfg) : cfg_(cfg) {}

// ===================== 文本循环检测 =====================
bool AgentGuard::checkTextLoop(const std::string& kind, const std::string& newText) {
    if (kind == "think") think_history_.push_back(newText);
    else                 content_history_.push_back(newText);
    return isTextLoop(kind);
}

bool AgentGuard::isTextLoop(const std::string& kind) {
    auto& h = (kind == "think") ? think_history_ : content_history_;

    if (h.size() >= 2 && h.back().size() >= cfg_.min_section_chars
        && h[h.size() - 2] == h.back()) {
        std::string reason = "[" + kind + " 逐轮] 本轮文本与上一轮完全一致（"
                           + std::to_string(h.back().size()) + " 字符）";
        logLoop("文本循环(" + kind + "·逐轮重复)", reason, 2, h.back(), h.back());
        return true;
    }

    std::string joined_all;
    for (const auto& s : h) { joined_all += s; joined_all += '\n'; }
    if (joined_all.size() < cfg_.guard_min_text_chars) return false;

    std::map<std::string, int> cnt;
    std::istringstream ss(joined_all);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.size() < cfg_.min_section_chars) continue;
        ++cnt[line];
    }
    for (const auto& [seg, n] : cnt) {
        if (n >= cfg_.max_number_of_cycles) {
            std::string reason = "[" + kind + " 段] 文本 \"" + seg.substr(0, 60)
                               + (seg.size() > 60 ? "…" : "") + "\" 出现 " + std::to_string(n)
                               + " 次（阈值 " + std::to_string(cfg_.max_number_of_cycles) + "）";
            logLoop("文本循环(" + kind + ")", reason, n, seg, h.back());
            return true;
        }
    }
    return false;
}

// ===================== 工具循环 / 连续错误 =====================
bool AgentGuard::checkToolLoop(const std::string& name, const std::vector<std::string>& params,
                               bool ok, int round) {
    ToolCallInfo tc;
    tc.name = name;
    tc.fingerprint = fingerprintOf(name, params);
    tc.round = round;
    tc.ok = ok;
    tool_history_.push_back(std::move(tc));

    if (!ok) {
        int cons = 0;
        for (auto it = tool_history_.rbegin(); it != tool_history_.rend() && !it->ok; ++it) ++cons;
        if (cons >= cfg_.tool_max_consecutive_errors) {
            logLoop("工具连续错误", "工具 " + name + " 连续失败 " + std::to_string(cons)
                    + " 次（阈值 " + std::to_string(cfg_.tool_max_consecutive_errors) + "）", cons);
            return true;
        }
    }
    if (isConsecutiveToolLoop()) return true;
    if (isGroupToolLoop()) return true;
    return false;
}

bool AgentGuard::isConsecutiveToolLoop() {
    if (tool_history_.size() < (std::size_t)cfg_.tool_cycle_max) return false;
    const auto& last = tool_history_.back();
    int run = 0;
    for (auto it = tool_history_.rbegin(); it != tool_history_.rend(); ++it) {
        if (it->name == last.name && it->fingerprint == last.fingerprint) ++run;
        else break;
    }
    if (run >= cfg_.tool_cycle_max) {
        logLoop("工具循环(连续)", "工具 " + last.name + " 连续调用相同参数 " + std::to_string(run)
                + " 次（阈值 " + std::to_string(cfg_.tool_cycle_max) + "），指纹 " + last.fingerprint.substr(0, 8), run);
        return true;
    }
    return false;
}

bool AgentGuard::isGroupToolLoop() {
    if (tool_history_.size() < 3) return false;
    const auto& a = tool_history_[tool_history_.size() - 3];
    const auto& b = tool_history_[tool_history_.size() - 2];
    const auto& c = tool_history_[tool_history_.size() - 1];
    std::string group = a.fingerprint + "|" + b.fingerprint + "|" + c.fingerprint;
    int curRound = c.round;
    int cnt = 0;
    for (std::size_t i = 0; i + 3 <= tool_history_.size(); ++i) {
        if (tool_history_[i + 2].round < curRound - 3) continue;
        std::string g = tool_history_[i].fingerprint + "|"
                      + tool_history_[i + 1].fingerprint + "|" + tool_history_[i + 2].fingerprint;
        if (g == group) ++cnt;
    }
    if (cnt >= cfg_.tool_group_cycle_max) {
        logLoop("工具循环(分组)", "3 工具组 [" + a.name + " → " + b.name + " → " + c.name
                + "] 在近 3 轮出现 " + std::to_string(cnt) + " 次（阈值 "
                + std::to_string(cfg_.tool_group_cycle_max) + "）", cnt);
        return true;
    }
    return false;
}

// ===================== 循环日志 =====================
void AgentGuard::logLoop(const std::string& category, const std::string& reason, int count,
                         const std::string& matchText, const std::string& fullText) {
    ++warn_count_;
    last_category_ = category;
    last_reason_ = reason;

    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", &tmv);

    std::string line = std::string(ts) + " [GUARD] 类别=" + category + " 次数="
                     + std::to_string(count) + " 触发=" + reason + "\n";
    if (!matchText.empty()) line += "  匹配块: " + matchText + "\n";
    if (!fullText.empty())  line += "  循环文本: " + fullText + "\n";
    bool fresh = true;
    {
        std::ifstream chk(log_path_, std::ios::binary);
        if (chk) { chk.seekg(0, std::ios::end); fresh = (chk.tellg() == 0); }
    }
    std::ofstream f(log_path_, std::ios::app | std::ios::binary);
    if (f) {
        if (fresh) { const char bom[3] = {(char)0xEF, (char)0xBB, (char)0xBF}; f.write(bom, 3); }
        f.write(line.data(), (std::streamsize)line.size());
    }
    if (log_) log_("[GUARD] " + category + "：" + reason);
}

// 流式实时循环命中落日志（实时检测已在 planner 的流式回调中判定并中断，这里只补 guard 日志）
void AgentGuard::logTextLoopHit(const std::string& kind, const std::string& reason,
                                const std::string& matchText, const std::string& fullText) {
    logLoop("文本循环(" + kind + "·流式实时)", reason, 1, matchText, fullText);
}

// 外部判定源的循环警告（llm_error 连续重试升级等）：与各检测器同一 logLoop 口径
//（warn_count +1 / last_category_ / last_reason_ / 落 llm.loop.log），只是没有检测器历史。
int AgentGuard::noteWarn(const std::string& category, const std::string& reason) {
    logLoop(category, reason, warn_count_ + 1);
    return warn_count_;
}

} // namespace agent::infra::detail
