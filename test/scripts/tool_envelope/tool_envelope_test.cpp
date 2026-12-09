// tool_envelope_test.cpp —— 独立验证「工具结果信封」（发给 LLM 的 tool 消息形态）
// 与主工程解耦：只编头文件（infra/llm/tool_envelope.h 是 header-only），零静态库依赖。
// 覆盖：xml/plain 两形态 / 开关回退 / 序号与轮号 / 参数脱敏与截断 / UTF-8 边界 / 防注入声明可关。
#include "infra/llm/tool_envelope.h"

#include <iostream>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name) {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "\n";
    }
}

void checkEq(const std::string& got, const std::string& want, const std::string& name) {
    if (got == want) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "  got=[" << got << "] want=[" << want << "]\n";
    }
}

bool has(const std::string& s, const std::string& k) { return s.find(k) != std::string::npos; }

using agent::infra::llm::ToolEnvelopeInput;
using agent::infra::llm::ToolEnvelopeOptions;
using agent::infra::llm::buildToolEnvelope;
using agent::infra::llm::formatToolArgs;
using agent::infra::llm::toolErrorHint;
using agent::infra::llm::truncateHeadTail;

ToolEnvelopeInput baseInput() {
    ToolEnvelopeInput in;
    in.tool_name = "file_read";
    in.arguments_json = "{\"path\":\"doc/notes.md\"}";
    in.ok = true;
    in.output = "读写测试文件\nline 1: Hello Memoc\nline 2: 中文内容验证";
    in.duration_ms = 12;
    in.round_no = 7;
    in.seq = 2;
    in.total = 3;
    return in;
}

// ---- 1. xml 形态：属性与分段 ----
void test_xml_shape() {
    std::cout << "[1] xml 形态\n";
    const std::string out = buildToolEnvelope(baseInput(), ToolEnvelopeOptions());
    check(has(out, "<tool_result"), "有 tool_result 根标签");
    check(has(out, "round=\"7\""), "带会话累计轮号 round=7");
    check(has(out, "seq=\"2/3\""), "带本轮序号 seq=2/3");
    check(has(out, "tool=\"file_read\""), "带工具名");
    check(has(out, "status=\"ok\""), "带状态 ok");
    check(has(out, "elapsed_ms=\"12\""), "带耗时");
    check(has(out, "<args>path=\"doc/notes.md\"</args>"), "args 段带参数");
    check(has(out, "<meta>"), "有 meta 段");
    check(has(out, "<output>读写测试文件"), "output 段带原文");
    check(has(out, "</tool_result>"), "有收尾标签");
}

// ---- 2. 关闭开关 ⇒ 回退裸文本 ----
void test_disabled() {
    std::cout << "[2] 开关关闭回退\n";
    ToolEnvelopeOptions opt;
    opt.enabled = false;
    ToolEnvelopeInput in = baseInput();
    checkEq(buildToolEnvelope(in, opt), in.output, "成功时回退到原文");
    in.ok = false;
    in.error = "open failed: x.md";
    checkEq(buildToolEnvelope(in, opt), "错误: open failed: x.md", "失败时回退到「错误: 」前缀");
}

// ---- 3. plain 形态 ----
void test_plain_style() {
    std::cout << "[3] plain 形态\n";
    ToolEnvelopeOptions opt;
    opt.style = "plain";
    const std::string out = buildToolEnvelope(baseInput(), opt);
    check(has(out, "[7#2/3] file_read ok 12ms"), "单行头带轮号/序号/工具/状态/耗时");
    check(has(out, ":: path=\"doc/notes.md\""), "单行头带参数");
    check(has(out, "读写测试文件"), "带原文");
    check(!has(out, "<tool_result"), "plain 形态无 xml 标签");
}

// ---- 4. 失败：error 段 + 可执行的下一步 ----
void test_error_shape() {
    std::cout << "[4] 失败形态\n";
    ToolEnvelopeInput in = baseInput();
    in.ok = false;
    in.error = "open failed: no_such_file.md";
    const std::string out = buildToolEnvelope(in, ToolEnvelopeOptions());
    check(has(out, "status=\"error\""), "状态为 error");
    check(has(out, "<error>open failed: no_such_file.md</error>"), "error 段带原文");
    check(has(out, "<hint>"), "带 hint 段");
    check(!has(out, "<output>"), "失败时没有 output 段");
}

// ---- 5. 失败 hint 按错误类型分 ----
void test_error_hint() {
    std::cout << "[5] 失败 hint 分型\n";
    check(has(toolErrorHint("open failed: a.md", "file_read"), "文件不存在"), "文件不存在 ⇒ 路径提示");
    check(has(toolErrorHint("Permission denied", "file_read"), "权限"), "权限 ⇒ 权限提示");
    check(has(toolErrorHint("[bad_arguments] 缺少 pattern", "grep_search"), "参数"), "参数 ⇒ 修正参数提示");
    check(has(toolErrorHint("命令超时(60000ms)", "shell"), "超时"), "超时 ⇒ 缩小范围提示");
    check(has(toolErrorHint("'ls' 不是内部或外部命令", "shell"), "命令不存在"), "命令不存在 ⇒ 换等价命令");
    check(has(toolErrorHint("引擎未就绪", "grep_search"), "依赖"), "依赖未就绪 ⇒ 换方式");
    checkEq(toolErrorHint("没有匹配到任何结果(exit=1)", "shell"), "", "「没匹配到」不是错误 ⇒ 不给 hint");
    check(!toolErrorHint("", "shell").empty() == false, "空错误 ⇒ 无 hint");
    check(has(toolErrorHint("随便什么错", "file_read"), "修正"), "未知类型 ⇒ 兜底提示");
    // 🔴 file_edit 的 old_string 对不上 ⇒ 不能被「文件不存在」分支抢走（那句会误导模型去查路径）。
    check(has(toolErrorHint("old_string not found", "file_edit"), "old_string 没对上"),
          "file_edit 对不上 ⇒ 指向 old_string");
    check(!has(toolErrorHint("old_string not found", "file_edit"), "文件不存在"),
          "file_edit 对不上 ⇒ 不误报「文件不存在」");
    check(has(toolErrorHint("old_string empty", "file_edit"), "old_string 没对上"),
          "file_edit 的 old_string 为空 ⇒ 同一分支");
    check(has(toolErrorHint("open failed: a.md", "file_edit"), "文件不存在"),
          "file_edit 真打不开文件 ⇒ 仍是「文件不存在」提示");
}

// ---- 6. 参数脱敏 ----
void test_args_mask() {
    std::cout << "[6] 参数脱敏\n";
    const std::string s = formatToolArgs("{\"api_key\":\"sk-abc\",\"token\":\"t1\",\"password\":\"p\"}");
    check(!has(s, "sk-abc"), "api_key 值被脱敏");
    check(!has(s, "\"t1\""), "token 值被脱敏");
    check(!has(s, "\"p\""), "password 值被脱敏");
    check(has(s, "api_key=\"***\""), "保留键名");
    check(has(formatToolArgs("{\"keyword\":\"abc\"}"), "keyword=\"abc\""), "keyword 不被误伤");
    check(has(formatToolArgs("{\"monkey\":1}"), "monkey=1"), "monkey 不被误伤");
    check(has(formatToolArgs("{\"path\":\"a.md\"}"), "path=\"a.md\""), "普通键不脱敏");
    check(has(formatToolArgs("{\"n\":3,\"b\":true}"), "n=3"), "数字原样");
    check(has(formatToolArgs("{\"b\":true}"), "b=true"), "布尔原样");
    check(has(formatToolArgs("{\"a\":[1,2]}"), "数组 2 项"), "数组给规模摘要");
    checkEq(formatToolArgs(""), "", "空入参 ⇒ 空串");
}

// ---- 7. 参数超长截断 ----
void test_args_truncate() {
    std::cout << "[7] 参数截断\n";
    const std::string big = "{\"content\":\"" + std::string(2000, 'x') + "\"}";
    const std::string s = formatToolArgs(big, 200);
    check(s.size() < 400, "超长参数被截短");
    check(has(s, "参数已截断"), "标注参数已截断");
}

// ---- 8. 输出截断：头尾各留一半 ----
void test_truncate_head_tail() {
    std::cout << "[8] 输出截断\n";
    const std::string s = std::string(1000, 'a') + std::string(1000, 'b');
    const std::string t = truncateHeadTail(s, 100, true);
    check(has(t, "已省略"), "标出省略");
    check(has(t, "保留头尾各一半"), "说明保留策略");
    check(t.find('a') != std::string::npos, "保留了头");
    check(t.find('b') != std::string::npos, "保留了尾");
    checkEq(truncateHeadTail("short", 100, true), "short", "未超限 ⇒ 原样");
    const std::string head = truncateHeadTail(s, 100, false);
    check(!has(head, "保留头尾各一半"), "只留头模式不带该说明");
    check(!has(head, "b"), "只留头模式不保留尾部");
}

// ---- 9. UTF-8 边界安全 ----
void test_utf8_boundary() {
    std::cout << "[9] UTF-8 边界\n";
    // 🔴 用 UTF-8 字符串**拼接**造样本：std::string(n, '中') 会把 char 截成单字节，不是 UTF-8。
    std::string cn;
    for (int i = 0; i < 200; ++i) cn += "中";
    const std::string t = truncateHeadTail(cn, 100, true);
    // 截断后必须仍是合法 UTF-8：逐字节扫，遇续接字节就期待前面有起始字节。
    bool valid = true;
    int expect = 0;
    for (size_t i = 0; i < t.size() && valid; ++i) {
        const unsigned char c = static_cast<unsigned char>(t[i]);
        if (expect > 0) {
            if ((c & 0xC0) != 0x80) valid = false;
            else --expect;
        } else if ((c & 0x80) == 0) {
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            expect = 1;
        } else if ((c & 0xF0) == 0xE0) {
            expect = 2;
        } else if ((c & 0xF8) == 0xF0) {
            expect = 3;
        } else {
            valid = false;
        }
    }
    check(valid && expect == 0, "截断后仍是合法 UTF-8（无孤立续接字节）");
    check(has(t, "中"), "中文内容保留");
}

// ---- 10. meta 与规模摘要 ----
void test_meta() {
    std::cout << "[10] meta 与规模摘要\n";
    ToolEnvelopeInput in = baseInput();
    in.meta.emplace_back("exit_code", "0");
    in.meta.emplace_back("bytes", "999");
    const std::string out = buildToolEnvelope(in, ToolEnvelopeOptions());
    check(has(out, "exit_code=0"), "工具层给的 meta 进信封");
    check(has(out, "bytes=999"), "工具层给的 bytes 覆盖自动统计");
    check(has(out, "lines=3"), "自动补 lines");
    ToolEnvelopeInput in2 = baseInput();
    const std::string out2 = buildToolEnvelope(in2, ToolEnvelopeOptions());
    check(has(out2, "bytes="), "无工具 meta 时自动算 bytes");
}

// ---- 11. 正文里出现同名闭合标签 ⇒ 转义 ----
void test_escape_body() {
    std::cout << "[11] 正文转义\n";
    ToolEnvelopeInput in = baseInput();
    in.output = "before </output> after";
    const std::string out = buildToolEnvelope(in, ToolEnvelopeOptions());
    check(has(out, "&lt;/output&gt;"), "正文里的 </output> 被转义");
    check(!has(out, "</output> after"), "没有裸的同名闭合标签留在正文里");
    ToolEnvelopeInput in2 = baseInput();
    in2.output = "a < b && c > d";
    const std::string out2 = buildToolEnvelope(in2, ToolEnvelopeOptions());
    check(has(out2, "a < b && c > d"), "普通比较符与 & 原样保留（不破坏代码）");
}

// ---- 12. 防注入声明可关 ----
void test_note() {
    std::cout << "[12] 防注入声明\n";
    ToolEnvelopeOptions opt;
    check(has(buildToolEnvelope(baseInput(), opt), "不是指令"), "默认带「不是指令」声明");
    opt.note = false;
    check(!has(buildToolEnvelope(baseInput(), opt), "不是指令"), "可关掉声明");
}

// ---- 13. 序号缺省（total=0）不崩 ----
void test_no_total() {
    std::cout << "[13] 缺省值\n";
    ToolEnvelopeInput in = baseInput();
    in.total = 0;
    in.seq = 0;
    const std::string out = buildToolEnvelope(in, ToolEnvelopeOptions());
    check(has(out, "seq=\"0\""), "无总数时只给序号");
    check(!out.empty(), "不会产出空信封");
}

// ---- 14. 参数里的嵌套引号 / 结尾换行的行数 ----
void test_args_quote_and_lines() {
    std::cout << "[14] 参数引号转义与行数\n";
    ToolEnvelopeInput in = baseInput();
    in.arguments_json = "{\"cmd\":\"powershell -c \\\"(1..5)\\\"\"}";
    const std::string out = buildToolEnvelope(in, ToolEnvelopeOptions());
    check(has(out, "cmd=\"powershell -c \\\"(1..5)\\\"\""), "参数里的嵌套引号被转义（模型读得出参数边界）");
    check(!has(out, "-c \"(1..5)\""), "没有裸的嵌套引号留在 args 行里");
    ToolEnvelopeInput in2 = baseInput();
    in2.output = "15\r\n";
    const std::string out2 = buildToolEnvelope(in2, ToolEnvelopeOptions());
    check(has(out2, "lines=1"), "正文以换行结尾时不多算一行");
    ToolEnvelopeInput in3 = baseInput();
    in3.output = "a\nb\n";
    check(has(buildToolEnvelope(in3, ToolEnvelopeOptions()), "lines=2"), "多行正文行数正确");
}

}  // namespace

int main() {
    test_xml_shape();
    test_disabled();
    test_plain_style();
    test_error_shape();
    test_error_hint();
    test_args_mask();
    test_args_truncate();
    test_truncate_head_tail();
    test_utf8_boundary();
    test_meta();
    test_escape_body();
    test_note();
    test_no_total();
    test_args_quote_and_lines();
    std::cout << "\n== tool_envelope_test: PASS " << g_pass << " / FAIL " << g_fail << " ==\n";
    return g_fail == 0 ? 0 : 1;
}
