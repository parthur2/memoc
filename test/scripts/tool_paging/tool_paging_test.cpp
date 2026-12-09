// tool_paging_test.cpp —— 工具「分段读 / 编码安全 / 上限口径」的回归测试。
// 覆盖：utf8Slice 边界切片 / UTF-16 BOM 解码 / MD5 短码 / 上限口径（读法 C + 40KB 下限）/
//       整行切片（sliceByLines）/ file_read 的 offset+limit 分段读与真实 next_offset。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_result.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "support/ctx_limit.h"
#include "support/md5.h"
#include "support/text_util.h"

using agent::infra::AgentContext;
using agent::infra::ToolCall;
using agent::infra::ToolResult;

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

// 取 meta 里的键值（没有则空串）。
std::string metaOf(const ToolResult& r, const std::string& key) {
    for (const auto& kv : r.meta) {
        if (kv.first == key) return kv.second;
    }
    return std::string();
}

// 从回执的「继续读请把 offset 设为 N」里抠出数字：只认数字，不依赖后面的标点。
std::string nextOffsetFromReceipt(const std::string& out, bool* found) {
    const std::string mark = "继续读请把 offset 设为 ";
    const std::size_t p = out.find(mark);
    if (p == std::string::npos) {
        *found = false;
        return std::string();
    }
    std::size_t i = p + mark.size();
    const std::size_t b = i;
    while (i < out.size() && out[i] >= '0' && out[i] <= '9') ++i;
    *found = i > b;
    return out.substr(b, i - b);
}

// 读整个文件（二进制）。
std::string readFileAll(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// 临时项目目录 + 一个约 130KB 的中文样本文件（> 40KB 下限 ⇒ 能测到分段读）。
std::filesystem::path makeProject() {
    auto base = std::filesystem::temp_directory_path() / "memoc_tool_paging_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    std::string body;
    const std::string filler(200, 'x');
    for (int i = 0; i < 600; ++i) {
        body += "第" + std::to_string(i) + "行中文内容" + filler + "\n";
    }
    std::ofstream(base / "sample.txt", std::ios::binary) << body;
    return base;
}

// 构造一个上下文 128K 的会话（⇒ 工具输出上限落到 40KB 下限）。
AgentContext makeCtx(const std::string& project_dir) {
    AgentContext ctx;
    ctx.session_id = "paging_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.project_dir = project_dir;
    ctx.llm.context_window = 131072;
    return ctx;
}

// 调一次 builtin 工具。
ToolResult callTool(const AgentContext& ctx, const std::string& name, const std::string& args) {
    ToolCall tc;
    tc.name = name;
    tc.arguments_json = args;
    return agent::infra::ToolsManager::instance().execute(ctx, tc);
}

// utf8Slice：按字节偏移切片，两端都落在字符边界上。
void testUtf8Slice() {
    const std::string s = "abc中文def";
    const std::string mid = memoc::util::utf8Slice(s, 3, 4);
    check(!mid.empty() && memoc::util::isValidUtf8(mid), "切出来的片段是合法 UTF-8", mid);
    check(mid.find("中") != std::string::npos, "切点落在字符边界上（中文没被劈开）", mid);
    const std::string tail = memoc::util::utf8Slice(s, 100, 10);
    check(tail.empty(), "offset 越界 ⇒ 空串", tail);
    const std::string all = memoc::util::utf8Slice(s, 0, 999);
    check(all == s, "length 超界 ⇒ 切到末尾", all);
}

// UTF-16（BOM）解码：LE / BE 都要还原成同样的 UTF-8 文本。
void testUtf16Decoding() {
    const std::string utf8 = "A中B";
    std::string le;
    le.push_back((char)0xFF);
    le.push_back((char)0xFE);
    le.push_back('A');
    le.push_back(0);
    le.push_back((char)0x2D);
    le.push_back((char)0x4E);
    le.push_back('B');
    le.push_back(0);
    std::string be;
    be.push_back((char)0xFE);
    be.push_back((char)0xFF);
    be.push_back(0);
    be.push_back('A');
    be.push_back((char)0x4E);
    be.push_back((char)0x2D);
    be.push_back(0);
    be.push_back('B');
    check(memoc::util::utf16BomToUtf8(le) == utf8, "UTF-16LE BOM 解码正确",
          memoc::util::utf16BomToUtf8(le));
    check(memoc::util::utf16BomToUtf8(be) == utf8, "UTF-16BE BOM 解码正确",
          memoc::util::utf16BomToUtf8(be));
    check(memoc::util::bytesToUtf8(le) == utf8, "bytesToUtf8 认得 UTF-16 BOM（不再按 GBK 解）",
          memoc::util::bytesToUtf8(le));
    check(memoc::util::utf16BomToUtf8("plain") == "plain", "非 UTF-16 原样返回");
}

// MD5 短码：用 RFC 1321 的已知向量兜住实现。
void testMd5() {
    check(memoc::util::md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72",
          "MD5(\"abc\") 与 RFC 向量一致", memoc::util::md5Hex("abc"));
    check(memoc::util::md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e",
          "MD5(空串) 与 RFC 向量一致");
    check(memoc::util::md5Short("abc", 8) == "90015098", "短码取前 8 位",
          memoc::util::md5Short("abc", 8));
}

// 工具输出上限 = 上下文 / 6 / 3 个 token，再按真实字节/token 折算；下限 40KB。
void testContextLimit() {
    check(memoc::util::toolOutputLimitBytes(131072) == 40 * 1024,
          "128K 上下文 ⇒ 落到 40KB 下限", std::to_string(memoc::util::toolOutputLimitBytes(131072)));
    check(memoc::util::toolOutputLimitBytes(262144) == 50972,
          "256K 上下文 ⇒ 50,972 字节（读法 C）",
          std::to_string(memoc::util::toolOutputLimitBytes(262144)));
    check(memoc::util::toolOutputLimitBytes(0) == 40 * 1024,
          "上下文未知 ⇒ 按 128K 兜底 ⇒ 40KB 下限",
          std::to_string(memoc::util::toolOutputLimitBytes(0)));
    check(memoc::util::toolOutputLimitBytes(1048576) == 203889,
          "1M 上下文 ⇒ 203,889 字节（1M/18×3.5）",
          std::to_string(memoc::util::toolOutputLimitBytes(1048576)));
    check(memoc::util::lineSnapToleranceBytes(40960) == 8192,
          "整行补齐容差 = 上限的 20%（40KB ⇒ 8KB）",
          std::to_string(memoc::util::lineSnapToleranceBytes(40960)));
}

// 整行读取：末行读完整；整行超容差 ⇒ 字节硬截断 + 真实 next offset。
void testSliceByLines() {
    std::string s;
    for (int i = 0; i < 10; ++i) s += "line000" + std::to_string(i) + "\n";
    memoc::util::LineSlice a = memoc::util::sliceByLines(s, 0, 40, 8);
    check(a.whole_line, "整行读完（末行读完整）", std::to_string(a.end));
    check(a.text.size() == 44, "内容 = 5 行整行（末行补齐到行尾）", std::to_string(a.text.size()));
    check(a.next == 45, "next = 下一段真实起点（跨过换行符）", std::to_string(a.next));
    check(a.text.find("line0004") != std::string::npos, "含第 5 行", a.text);
    check(s[a.end] == '\n', "正文正好停在行尾（下一字节是换行符）");

    std::string one = std::string(100, 'x');
    memoc::util::LineSlice b = memoc::util::sliceByLines(one, 0, 40, 8);
    check(!b.whole_line, "整行超容差 ⇒ 退回字节截断");
    check(b.text.size() == 40, "字节截断长度 = 上限", std::to_string(b.text.size()));
    check(b.next == 40, "next = 真实截断位置（不回退）", std::to_string(b.next));

    memoc::util::LineSlice c = memoc::util::sliceByLines(one, 0, 40, 60);
    check(c.whole_line && c.text.size() == 100, "容差够 ⇒ 整行读完", std::to_string(c.text.size()));

    memoc::util::LineSlice d = memoc::util::sliceByLines(s, 80, 40, 8);
    check(d.whole_line && d.text.size() == 10, "剩余不足一窗 ⇒ 读完剩余",
          std::to_string(d.text.size()));
}

// file_read：回执头写清窗口，meta 的 next_offset 与回执文字一致。
void testFileReadReceipt(const AgentContext& ctx) {
    ToolResult r = callTool(ctx, "file_read", "{\"path\":\"sample.txt\"}");
    check(r.ok, "file_read 成功", r.error);
    check(contains(r.output, "total_bytes="), "回执头写清总字节数", r.output.substr(0, 120));
    check(contains(r.output, "offset=0"), "回执头写清 offset", r.output.substr(0, 120));
    check(contains(r.output, "shown_bytes="), "回执头写清本次字节数", r.output.substr(0, 120));
    check(contains(r.output, "mode=lines"), "回执头写清是否整行读取", r.output.substr(0, 120));

    ToolResult a = callTool(ctx, "file_read", "{\"path\":\"sample.txt\",\"offset\":0,\"limit\":40}");
    check(a.ok, "分段读成功", a.error);
    check(contains(a.output, "offset=0") && contains(a.output, "limit=40960"),
          "limit 小于 40KB 时抬到 40KB 下限", a.output.substr(0, 140));
    check(contains(a.output, "第0行"), "第一段从文件头开始", a.output.substr(0, 200));
    check(memoc::util::isValidUtf8(a.output), "第一段是合法 UTF-8");

    ToolResult b = callTool(ctx, "file_read", "{\"path\":\"sample.txt\",\"offset\":40000,\"limit\":40}");
    check(b.ok && b.output.find("第0行") == std::string::npos, "第二段不再重复文件头",
          b.output.substr(0, 200));
    check(memoc::util::isValidUtf8(b.output), "第二段是合法 UTF-8");
}

// 按回执给的 next offset 续读：能对上、不重读、且落在整行边界上。
void testFileReadNextOffset(const AgentContext& ctx) {
    ToolResult a = callTool(ctx, "file_read", "{\"path\":\"sample.txt\",\"offset\":0,\"limit\":40}");
    bool found = false;
    const std::string nxt = nextOffsetFromReceipt(a.output, &found);
    check(found, "回执给出下一段的真实起点", a.output.substr(0, 200));
    if (!found) return;
    check(metaOf(a, "next_offset") == nxt, "meta 的 next_offset 与回执文字一致",
          metaOf(a, "next_offset") + " vs " + nxt);
    check(metaOf(a, "mode") == "lines", "整行读取标记 mode=lines", metaOf(a, "mode"));
    const std::string full = readFileAll(ctx.project_dir + "/sample.txt");
    const std::size_t n = (std::size_t)std::stoull(nxt);
    check(n > 0 && n <= full.size() && full[n - 1] == '\n',
          "next 前面正好是被跨过的换行符（整行边界）", nxt);
    ToolResult c = callTool(ctx, "file_read",
                            "{\"path\":\"sample.txt\",\"offset\":" + nxt + ",\"limit\":40}");
    check(c.ok && contains(c.output, "offset=" + nxt), "按回执的 next offset 继续读能对上",
          c.output.substr(0, 140));
    check(c.output.find("第0行") == std::string::npos,
          "按 next offset 读到的不是第一段（不重读）", c.output.substr(0, 200));
}

}  // namespace

int main() {
    const auto base = makeProject();
    const std::string root = base.string();
    const AgentContext ctx = makeCtx(root);
    agent::infra::ToolsManager::instance().setBaseline(ctx.session_id,
                                                        agent::infra::builtinToolBaseline(),
                                                        {});

    testUtf8Slice();
    testUtf16Decoding();
    testMd5();
    testContextLimit();
    testSliceByLines();
    testFileReadReceipt(ctx);
    testFileReadNextOffset(ctx);

    std::error_code ec;
    std::filesystem::remove_all(base, ec);

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}
