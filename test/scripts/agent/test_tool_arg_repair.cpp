// test_tool_arg_repair.cpp —— 工具参数回喂前校验/修复 + 格式类 400 分类。
// 覆盖:非法参数识别 / 正文协议兜底 / 置空兜底 / 同名序号对号 / 剥除非法 tool_call。
#include "infra/entity/chunk.h"
#include "infra/entity/message.h"
#include "infra/entity/tool_call.h"
#include "infra/llm/llm_error_classify.h"
#include "infra/llm/tool_arg_repair.h"

#include <iostream>
#include <string>
#include <vector>

using namespace agent::infra;
using namespace agent::infra::llm;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 真实事故形态：服务端截断原生 arguments（2026-10-30 MiMo 真 LLM 取证）。
const char* kTruncated = R"({"pattern": "llm:token|terminal:output", "include": )";
const char* kValid = R"({"path": "src/main.tsx"})";
// 二次转义形态：解析出来是**字符串**而不是对象（历史重建链路踩过）。
const char* kDoubleEscaped = R"("{"pattern": "x", "include": ")";

// 协议标签：模型正文里带零宽字符（U+200B），解析层会先归一化掉。
// 🔴 用**显式码点**构造，不靠源码里的不可见字符 ⇒ 不会被编辑器/编码悄悄改掉。
std::string tag(const char* inner) {
    return std::string("<") + "\xE2\x80\x8B" + inner;
}

std::string openTag() { return tag("tool_call>"); }
std::string closeTag() { return tag("/tool_call>"); }

std::string xmlCall(const std::string& name, const std::string& params) {
    return openTag() + "<function=" + name + ">" + params + "</function>" + closeTag();
}

ToolCall makeCall(const std::string& name, const std::string& args) {
    ToolCall tc;
    tc.id = "call_1";
    tc.name = name;
    tc.arguments_json = args;
    return tc;
}

// ---- ① 可用性判定 ----
void testUsability() {
    check(isUsableToolArgs(kValid), "合法对象算可用");
    check(isUsableToolArgs("{}"), "空对象算可用");
    check(isUsableToolArgs(""), "空串算可用（无参调用）");
    check(!isUsableToolArgs(kTruncated), "截断参数不算可用");
    check(!isUsableToolArgs(kDoubleEscaped), "二次转义（字符串）不算可用");
    check(!isUsableToolArgs("[1,2]"), "数组不算可用");
    check(!isUsableToolArgs("123"), "数字不算可用");
}

// ---- ② 正文协议兜底（XML，含零宽字符标签）----
void testXmlFallback() {
    std::vector<ToolCall> calls{makeCall("grep_search", kTruncated)};
    const std::string text = xmlCall(
        "grep_search",
        "<parameter=pattern>llm:token</parameter>"
        "<parameter=include>*.ts,*.tsx</parameter>"
        "<parameter=max_matches>15</parameter>");
    const ToolArgRepair st = repairToolCallArgs(&calls, text);
    check(st.repaired == 1, "截断参数被修复 1 个", std::to_string(st.repaired));
    check(st.from_text == 1, "走的是正文兜底", std::to_string(st.from_text));
    check(isUsableToolArgs(calls[0].arguments_json), "修复后参数可用");
    check(calls[0].arguments_json.find("*.ts,*.tsx") != std::string::npos,
          "兜底取到了正文里的完整参数", calls[0].arguments_json);
}

// ---- ②b 正文协议兜底（**无**零宽字符的裸标签）----
void testBareTagFallback() {
    std::vector<ToolCall> calls{makeCall("grep_search", kTruncated)};
    const std::string text =
        "<tool_call><function=grep_search>"
        "<parameter=pattern>bare</parameter>"
        "<parameter=include>*.ts</parameter>"
        "</function></tool_call>";
    const ToolArgRepair st = repairToolCallArgs(&calls, text);
    check(st.from_text == 1, "裸标签（无零宽字符）也能兜底", std::to_string(st.from_text));
    check(calls[0].arguments_json.find("bare") != std::string::npos,
          "裸标签兜底取到了参数", calls[0].arguments_json);
}

// ---- ③ 正文协议兜底（JSON 兼容协议）----
void testJsonFallback() {
    std::vector<ToolCall> calls{makeCall("grep_search", kTruncated)};
    const std::string text =
        R"({"name": "grep_search", "arguments": {"pattern": "abc", "include": "src/**/*.ts"}})";
    const ToolArgRepair st = repairToolCallArgs(&calls, text);
    check(st.from_text == 1, "JSON 协议正文也能兜底", std::to_string(st.from_text));
    check(calls[0].arguments_json.find("src/**/*.ts") != std::string::npos,
          "JSON 兜底取到了完整参数", calls[0].arguments_json);
}

// ---- ④ 兜不出来 ⇒ 置空参数 ----
void testEmptyFallback() {
    std::vector<ToolCall> calls{makeCall("grep_search", kTruncated)};
    const ToolArgRepair st = repairToolCallArgs(&calls, "");
    check(st.repaired == 1, "无正文时也标记为已修复");
    check(st.to_empty == 1, "走的是置空兜底", std::to_string(st.to_empty));
    check(calls[0].arguments_json == "{}", "置空后参数是 {}", calls[0].arguments_json);
}

// ---- ⑤ 合法参数不动 ----
void testValidUntouched() {
    std::vector<ToolCall> calls{makeCall("file_read", kValid)};
    const ToolArgRepair st = repairToolCallArgs(&calls, "");
    check(st.repaired == 0, "合法参数不被改");
    check(calls[0].arguments_json == kValid, "合法参数原样保留", calls[0].arguments_json);
}

// ---- ⑥ 同名调用按序号对号（不能张冠李戴）----
void testSameNameOrdinal() {
    std::vector<ToolCall> calls{makeCall("grep_search", kTruncated),
                                makeCall("grep_search", kTruncated)};
    const std::string text =
        xmlCall("grep_search", "<parameter=pattern>first</parameter>") +
        xmlCall("grep_search", "<parameter=pattern>second</parameter>");
    const ToolArgRepair st = repairToolCallArgs(&calls, text);
    check(st.from_text == 2, "两个同名调用都兜底到了", std::to_string(st.from_text));
    check(calls[0].arguments_json.find("first") != std::string::npos,
          "第一个对上第一个", calls[0].arguments_json);
    check(calls[1].arguments_json.find("second") != std::string::npos,
          "第二个对上第二个", calls[1].arguments_json);
}

// ---- ⑦ 剥掉非法 tool_call（连带剥掉孤儿 tool 结果消息）----
void testStripInvalid() {
    std::vector<Message> msgs;
    Message asst;
    asst.role = MessageRole::Assistant;
    asst.tool_calls.push_back(makeCall("grep_search", kTruncated));
    asst.tool_calls.push_back(makeCall("file_read", kValid));
    msgs.push_back(asst);
    Message tool_bad;
    tool_bad.role = MessageRole::Tool;
    tool_bad.tool_call_id = "call_1";
    tool_bad.content = "tool result";
    msgs.push_back(tool_bad);
    const int n = stripInvalidToolCalls(&msgs);
    check(n == 1, "剥掉 1 个非法 tool_call", std::to_string(n));
    check(msgs[0].tool_calls.size() == 1, "assistant 只剩合法调用");
    check(msgs[0].tool_calls[0].name == "file_read", "剩下的是合法那个");
    check(msgs.size() == 1, "孤儿 tool 结果消息也一起剥掉（否则服务端报 tool id not found）");
}

// ---- ⑦b 合法调用不受影响（tool 结果消息保留）----
void testStripKeepsValid() {
    std::vector<Message> msgs;
    Message asst;
    asst.role = MessageRole::Assistant;
    asst.tool_calls.push_back(makeCall("file_read", kValid));
    msgs.push_back(asst);
    Message tool;
    tool.role = MessageRole::Tool;
    tool.tool_call_id = "call_1";
    tool.content = "tool result";
    msgs.push_back(tool);
    const int n = stripInvalidToolCalls(&msgs);
    check(n == 0, "没有非法调用就不剥", std::to_string(n));
    check(msgs.size() == 2, "合法场景消息数不变");
    check(msgs[1].role == MessageRole::Tool, "合法 tool 结果消息保留");
}

// ---- ⑧ 格式类 400 的分类 ----
void testFormatErrorClassify() {
    check(isRequestFormatError("LLM 服务端返回错误（model=mimo-v2.6-flash）："
                               "Invalid request parameters"),
          "Invalid request parameters 归格式类");
    check(isRequestFormatError("Invalid request parameters"), "裸文案也算格式类");
    check(isRequestFormatError("duplicate tool_call id"), "duplicate tool_call id 算格式类");
    check(!isRequestFormatError("Context size has been exceeded."), "上下文超限不是格式类");
    check(!isRequestFormatError("Invalid api key"), "鉴权失败不是格式类");
    check(!isTransientServerError("Invalid request parameters"),
          "格式类不当成瞬时故障（要的是修复重试，不是原样重发）");
}

}  // namespace

int main() {
    testUsability();
    testXmlFallback();
    testBareTagFallback();
    testJsonFallback();
    testEmptyFallback();
    testValidUntouched();
    testSameNameOrdinal();
    testStripInvalid();
    testStripKeepsValid();
    testFormatErrorClassify();
    std::cout << (g_fail == 0 ? "ALL PASS" : "HAS FAILURE")
              << "  pass=" << g_pass << " fail=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
