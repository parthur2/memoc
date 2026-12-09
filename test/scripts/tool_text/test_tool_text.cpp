// test_tool_text.cpp —— 正文协议文本 → 工具调用（tool_text 模块）的回归测试。
// 覆盖:JSON 协议(minimax) / XML 协议(deepseek 等) / 零宽字符容错 / 协议不匹配兜底 / 非工具 JSON 跳过 / 非法输入不崩 / strip 剥协议文本。
// 断言:每项独立 PASS/FAIL;任一 FAIL → 退出码 1。
#include <cstdio>
#include <string>
#include <vector>

#include "infra/llm/tool_text.h"

using agent::infra::ToolCall;
namespace tt = agent::infra::llm;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

const char* kMiniMax = "MiniMax-M3.1-Flash";
const char* kDeepSeek = "deepseek-chat";

// 从 arguments_json 里取某个参数值（粗粒度：够断言用）。
std::string argOf(const ToolCall& tc, const std::string& key) {
    const std::string k = "\"" + key + "\":\"";
    const size_t p = tc.arguments_json.find(k);
    if (p == std::string::npos) return "";
    const size_t s = p + k.size();
    const size_t e = tc.arguments_json.find('"', s);
    return e == std::string::npos ? "" : tc.arguments_json.substr(s, e - s);
}

}  // namespace
// ① JSON 协议（minimax 系）：正文里的 JSON 工具调用块解析
static void testJsonCalls() {
    {
        const std::string body =
            "I'll create it step by step.\n"
            "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"dir /b\"}}\n"
            "{\"name\": \"file_write\", \"arguments\": {\"path\": \"todo.html\", "
            "\"content\": \"<html></html>\"}}\n";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.size() == 2, "JSON: 两个调用都解析出来", "n=" + std::to_string(calls.size()));
        if (calls.size() == 2) {
            check(calls[0].name == "shell", "JSON: 第 1 个工具名", calls[0].name);
            check(calls[1].name == "file_write", "JSON: 第 2 个工具名", calls[1].name);
            check(argOf(calls[1], "path") == "todo.html", "JSON: 参数 path",
                  argOf(calls[1], "path"));
            check(argOf(calls[0], "cmd") == "dir /b", "JSON: 参数 cmd", argOf(calls[0], "cmd"));
        }
    }
    {
        // 多个调用挤在一行（实测模型会这么写）
        const std::string body =
            "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"a\"}}"
            "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"b\"}}";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.size() == 2, "JSON: 同行连写的两个调用", "n=" + std::to_string(calls.size()));
    }
    {
        // 步骤清单 JSON 不是工具调用 → 必须跳过
        const std::string body =
            "{\"section\":\"tasksteps\",\"steps\":[{\"index\":1,\"title\":\"写文件\"}]}\n"
            "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"dir\"}}\n";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.size() == 1, "JSON: 步骤清单 JSON 不被当工具调用", "n=" + std::to_string(calls.size()));
        if (calls.size() == 1) check(calls[0].name == "shell", "JSON: 跳过步骤清单后取到真调用", calls[0].name);
    }
    {
        // 数组形态
        const std::string body =
            "[{\"name\": \"shell\", \"arguments\": {\"cmd\": \"a\"}}, "
            "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"b\"}}]";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.size() == 2, "JSON: 数组形态的两个调用", "n=" + std::to_string(calls.size()));
    }
}

// ① JSON 协议：strip 剥协议文本 / 非法 JSON 不崩 / 空内容
static void testJsonStrip() {
    {
        // strip：协议文本剥掉，说明文字保留
        const std::string body =
            "先建文件。\n{\"name\": \"shell\", \"arguments\": {\"cmd\": \"dir\"}}\n做完了。\n";
        std::string s = tt::stripToolCallText(body, kMiniMax);
        check(!contains(s, "\"name\""), "JSON strip: 协议文本被剥掉", s);
        check(contains(s, "先建文件。") && contains(s, "做完了。"), "JSON strip: 说明文字保留", s);
    }
    {
        // 非法 JSON 不能崩
        const std::string body = "{\"name\": \"shell\", \"arguments\": {oops";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.empty(), "JSON: 非法文本不崩且解析为空", "n=" + std::to_string(calls.size()));
    }
    {
        // 空内容
        auto calls = tt::parseToolCallsFromText("", kMiniMax);
        check(calls.empty(), "JSON: 空内容返回空");
    }
}

// ② XML 协议（deepseek 等默认协议）：工具调用块解析 + 多参数反转义
static void testXmlCalls() {
    {
        const std::string body =
            "先看下目录。\n"
            "<tool_call>\n<function=shell>\n"
            "<parameter=command>dir /b</parameter>\n"
            "</function>\n</tool_call>\n";
        auto calls = tt::parseToolCallsFromText(body, kDeepSeek);
        check(calls.size() == 1, "XML: 解析出一个调用", "n=" + std::to_string(calls.size()));
        if (calls.size() == 1) {
            check(calls[0].name == "shell", "XML: 工具名", calls[0].name);
            check(argOf(calls[0], "command") == "dir /b", "XML: 参数值", argOf(calls[0], "command"));
        }
        std::string s = tt::stripToolCallText(body, kDeepSeek);
        check(!contains(s, "<function="), "XML strip: 协议块被剥掉", s);
        check(contains(s, "先看下目录。"), "XML strip: 说明文字保留", s);
    }
    {
        // 多参数 + 实体反转义
        const std::string body =
            "<tool_call><function=file_write>"
            "<parameter=path>a&amp;b.txt</parameter>"
            "<parameter=content>x &lt; y</parameter>"
            "</function></tool_call>";
        auto calls = tt::parseToolCallsFromText(body, kDeepSeek);
        check(calls.size() == 1, "XML: 多参数块解析出", "n=" + std::to_string(calls.size()));
        if (calls.size() == 1) {
            check(calls[0].name == "file_write", "XML: 多参数工具名", calls[0].name);
            check(argOf(calls[0], "path") == "a&b.txt", "XML: &amp; 反转义", argOf(calls[0], "path"));
            check(argOf(calls[0], "content") == "x < y", "XML: &lt; 反转义", argOf(calls[0], "content"));
        }
    }
}

// ② XML 协议：零宽字符容错 / 协议不匹配兜底 / 无协议文本原样返回
static void testXmlFallback() {
    {
        // 零宽字符（prompt 里的标签带 U+200B，模型照抄也会带）
        const std::string body =
            "<tool_call>\n<function=shell>\n<parameter=command>dir</parameter>\n"
            "</function>\n</tool_call>";
        auto calls = tt::parseToolCallsFromText(body, kDeepSeek);
        check(calls.size() == 1, "XML: 零宽字符标签也能解析", "n=" + std::to_string(calls.size()));
    }
    {
        // 协议不匹配兜底：XML 模型吐了 JSON 文本 → 也要能救回来
        const std::string body = "{\"name\": \"shell\", \"arguments\": {\"cmd\": \"dir\"}}";
        auto calls = tt::parseToolCallsFromText(body, kDeepSeek);
        check(calls.size() == 1, "兜底: XML 模型遇到 JSON 文本也能解析", "n=" + std::to_string(calls.size()));
    }
    {
        // JSON 模型吐了 XML 文本 → 也要能救回来
        const std::string body =
            "<tool_call><function=shell><parameter=command>dir</parameter></function></tool_call>";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.size() == 1, "兜底: JSON 模型遇到 XML 文本也能解析", "n=" + std::to_string(calls.size()));
    }
    {
        // 没有工具调用 → 空 + strip 原样返回
        const std::string body = "任务已完成，没有别的操作。";
        auto calls = tt::parseToolCallsFromText(body, kMiniMax);
        check(calls.empty(), "无协议文本: 解析为空");
        check(tt::stripToolCallText(body, kMiniMax) == body, "无协议文本: strip 原样返回");
    }
}

int main() {
    std::printf("tool_text_test —— 正文协议文本 → 工具调用\n");

    testJsonCalls();
    testJsonStrip();
    testXmlCalls();
    testXmlFallback();

    std::printf("\nRESULT: %s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    std::printf("fail=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}