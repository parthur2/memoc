// yaml_edit_test.cpp —— yaml 定点改写内核（yaml_edit.h）的契约测试
// 被测对象：src/utils/support/yaml_edit.h（header-only、零依赖、全 inline）。
// 钉死三件事：读（块标量正文是字面量）/ 写（只动指定键）/ 跨口径（yaml_mini 读回 == 写入内容）。
#include "utils/support/yaml_edit.h"   // ← 生产同源（src/ 在 include 路径上）
#include "utils/support/yaml_mini.h"   // ← 生产同源（真源解析口径）

#include <cstdio>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& what) {
    if (cond) { ++g_pass; std::printf("PASS  %s\n", what.c_str()); }
    else      { ++g_fail; std::printf("FAIL  %s\n", what.c_str()); }
    std::fflush(stdout);
}

void checkEq(const std::string& actual, const std::string& expected, const std::string& what) {
    if (actual == expected) {
        ++g_pass;
        std::printf("PASS  %s\n", what.c_str());
    } else {
        ++g_fail;
        std::printf("FAIL  %s\n        实际 [%s]\n        期望 [%s]\n",
                    what.c_str(), actual.c_str(), expected.c_str());
    }
    std::fflush(stdout);
}

// 一份带注释、带多键、system 块正文以 '#' 开头的 yaml（与真实 compress.yaml 同形）。
const char* kSample =
    "# compress.yaml —— 内部机制：上下文压缩\n"
    "#\n"
    "# 参数全部在本文件里 —— 改行为不改代码。\n"
    "name: compress\n"
    "enabled: true\n"
    "threshold_ratio: 0.5\n"
    "system: |-\n"
    "  你是上下文压缩助手。\n"
    "  ## 规则\n"
    "  1. 只保留与用户需求相关的信息。\n"
    "prompt: |-\n"
    "  ## 用户当前需求\n"
    "  {user_demand}\n"
    "\n"
    "  ## 工具执行结果\n"
    "  {tool_results}\n";

// 用 yaml_mini（生产解析器）读顶层键的字符串值。
std::string miniGet(const std::string& text, const std::string& key) {
    agent::YamlValue v = agent::yaml_parse(text);
    const agent::YamlValue* p = v.get(key);
    return p ? p->strOr("") : std::string();
}

int countTrailingNewlines(const std::string& s) {
    int n = 0;
    for (size_t i = s.size(); i > 0 && s[i - 1] == '\n'; --i) ++n;
    return n;
}

// ---- A. 读 ----
void testRead() {
    std::printf("--- A. readBlockScalar ---\n");
    std::string body;
    check(memoc::util::readBlockScalar(kSample, "system", &body), "A1 system 键存在且是块标量");
    checkEq(body,
            "你是上下文压缩助手。\n## 规则\n1. 只保留与用户需求相关的信息。",
            "A2 system 正文：去块缩进 + 行内 '#' 是内容不是注释");
    check(memoc::util::readBlockScalar(kSample, "prompt", &body), "A3 prompt 键存在");
    checkEq(body,
            "## 用户当前需求\n{user_demand}\n\n## 工具执行结果\n{tool_results}",
            "A4 prompt 正文：块内空行保留");
    check(!memoc::util::readBlockScalar(kSample, "nope", &body), "A5 不存在的键 ⇒ false");
    check(!memoc::util::readBlockScalar(kSample, "threshold_ratio", &body),
          "A6 非块标量的键 ⇒ false");
    check(!memoc::util::readBlockScalar(kSample, "system_extra", &body),
          "A7 同前缀的键不被误命中");
}

// ---- B. 写 ----
void testWrite() {
    std::printf("--- B. replaceBlockScalar ---\n");
    std::string next;
    std::string err;
    const std::string newSystem = "你是压缩助手。\n## 新规则\n2. 保留路径。";
    check(memoc::util::replaceBlockScalar(kSample, "system", newSystem, &next, &err),
          "B1 替换 system 段成功");
    check(next.find("# compress.yaml —— 内部机制：上下文压缩") != std::string::npos,
          "B2 文件头的注释原样保留");
    check(next.find("threshold_ratio: 0.5") != std::string::npos,
          "B3 其它键与键序原样保留");
    check(next.find("prompt: |-") != std::string::npos, "B4 prompt 段没被动过");
    check(next.find("  {user_demand}") != std::string::npos, "B5 prompt 正文原样保留");
    checkEq(std::to_string(countTrailingNewlines(next)),
            std::to_string(countTrailingNewlines(kSample)),
            "B6 文件末尾换行数不变（不凭空多插空行）");
    std::string back;
    check(memoc::util::readBlockScalar(next, "system", &back), "B7 替换后可读回");
    checkEq(back, newSystem, "B8 读回 == 写进去的内容（往返一致）");
    checkEq(miniGet(next, "system"), newSystem,
            "B9 yaml_mini（生产解析口径）读出的值 == 写进去的内容");
    checkEq(miniGet(next, "prompt"),
            "## 用户当前需求\n{user_demand}\n\n## 工具执行结果\n{tool_results}",
            "B10 yaml_mini 读出的 prompt 没被影响");
    std::string again;
    check(memoc::util::replaceBlockScalar(next, "system", newSystem, &again, &err),
          "B11 同一段再写一次成功");
    checkEq(again, next, "B12 同内容重复写 ⇒ 文件逐字不变（幂等，不累积空行）");
    std::string bad;
    check(!memoc::util::replaceBlockScalar(kSample, "nope", "x", &bad, &err),
          "B13 不存在的键 ⇒ false");
    check(!err.empty(), "B14 不存在的键 ⇒ err 有原因");
    check(!memoc::util::replaceBlockScalar(kSample, "threshold_ratio", "x", &bad, &err),
          "B15 非块标量的键 ⇒ false");
    check(!err.empty(), "B16 非块标量的键 ⇒ err 有原因");
}

// ---- C. 行尾风格 / 末尾换行 ----
void testLineEndings() {
    std::printf("--- C. 行尾风格与末尾换行 ---\n");
    std::string crlf;
    for (const char* p = kSample; *p; ++p) {
        crlf += *p;
        if (*p == '\n') crlf += '\r';
    }
    std::string next;
    std::string err;
    check(memoc::util::replaceBlockScalar(crlf, "system", "新正文", &next, &err),
          "C1 CRLF 文件替换成功");
    check(next.find("\r\n") != std::string::npos, "C2 CRLF 行尾保留");
    bool bareLf = false;
    for (size_t i = 0; i < next.size(); ++i) {
        if (next[i] == '\n' && (i == 0 || next[i - 1] != '\r')) { bareLf = true; break; }
    }
    check(!bareLf, "C3 每个 LF 都跟在 CR 后（没混进裸 LF）");
    std::string body;
    check(memoc::util::readBlockScalar(next, "system", &body), "C4 CRLF 文件可读回");
    checkEq(body, "新正文", "C5 CRLF 文件读回内容正确");

    std::string noNl = "a: 1\nsystem: |-\n  原正文";
    check(memoc::util::replaceBlockScalar(noNl, "system", "新正文", &next, &err),
          "C6 文件末尾无换行时替换成功");
    check(next.empty() || next[next.size() - 1] != '\n', "C7 文件末尾仍无换行");
    check(memoc::util::readBlockScalar(next, "system", &body), "C8 无末尾换行时可读回");
    checkEq(body, "新正文", "C9 无末尾换行时读回内容正确");
}

// ---- D. 正文首字符是 '#' 的写入（上一轮那个坑的回归）----
void testHashFirst() {
    std::printf("--- D. 正文以 '#' 开头（上一轮 YAML 坑的回归）---\n");
    const std::string body = "## 用户当前需求\n{user_demand}";
    std::string next;
    std::string err;
    check(memoc::util::replaceBlockScalar(kSample, "prompt", body, &next, &err),
          "D1 写入以 '#' 开头的正文成功");
    checkEq(miniGet(next, "prompt"), body,
            "D2 yaml_mini 读出的值完整（没被当注释吃掉、没被整段截断）");
}

}  // namespace

int main() {
    testRead();
    testWrite();
    testLineEndings();
    testHashFirst();
    std::printf("\n%s  (PASS=%d FAIL=%d)\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
