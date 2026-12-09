// tool_diff_test —— 逐行 diff 内核 + 工具说明强制策略 的独立单测。
// 被测对象：memoc::util::diffLineOps / groupLineHunks（src/utils/support/text_util.cpp）＋ agent::infra::applyToolDescPolicy（src/agent/infra/tool/toolsmanager/tool_desc_policy.cpp）。
// 断言：每项独立 PASS/FAIL，任一 FAIL → 退出码 1。
#include "support/text_util.h"
#include "infra/tool/toolsmanager/tool_desc_policy.h"

#include <cstdio>
#include <string>
#include <vector>

using memoc::util::LineHunk;
using memoc::util::LineOp;
using agent::infra::ToolDef;
using agent::infra::ToolDescAction;
using agent::infra::ToolDescPolicy;

static int g_pass = 0;
static int g_fail = 0;

static void check(const char* name, bool ok, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::printf("PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("FAIL  %s  %s\n", name, detail.c_str());
    }
}

static void checkEq(const char* name, const std::string& actual, const std::string& expected) {
    check(name, actual == expected,
          "⇒ 实际 [" + actual + "] / 期望 [" + expected + "]");
}

// 把逐行操作压成 "k:o:n:text|..." 便于整体比对。
static std::string dumpOps(const std::vector<LineOp>& ops) {
    std::string out;
    for (const auto& o : ops) {
        if (!out.empty()) out += "|";
        out += std::string(1, o.kind);
        out += ":" + std::to_string(o.old_line);
        out += ":" + std::to_string(o.new_line);
        out += ":" + o.text;
    }
    return out;
}

static int countKind(const std::vector<LineOp>& ops, char k) {
    int n = 0;
    for (const auto& o : ops) if (o.kind == k) ++n;
    return n;
}

// ---------------- diffLineOps ----------------
// diffLineOps：基础形态（无变化/替换/新建/删除/追加）。
static void testDiffOpsBasics() {
    // 无变化：全是上下文
    {
        auto ops = memoc::util::diffLineOps("a\nb\n", "a\nb\n");
        checkEq("无变化 → 全上下文", dumpOps(ops), " :1:1:a| :2:2:b");
    }
    // 单点替换：顺序必须是「先删后增」（unified diff 惯例）
    {
        auto ops = memoc::util::diffLineOps("a\nb\nc\n", "a\nX\nc\n");
        checkEq("单点替换 → 上下文,删,增", dumpOps(ops),
                " :1:1:a|-:2:0:b|+:0:2:X| :3:3:c");
        check("替换的增删各 1", countKind(ops, '-') == 1 && countKind(ops, '+') == 1);
    }
    // 新建文件：before 为空 → 全增
    {
        auto ops = memoc::util::diffLineOps("", "x\ny\n");
        checkEq("新建文件 → 全增", dumpOps(ops), "+:0:1:x|+:0:2:y");
    }
    // 删除文件：after 为空 → 全删
    {
        auto ops = memoc::util::diffLineOps("x\ny\n", "");
        checkEq("删除文件 → 全删", dumpOps(ops), "-:1:0:x|-:2:0:y");
    }
    // 追加一行
    {
        auto ops = memoc::util::diffLineOps("a\n", "a\nb\n");
        checkEq("追加一行 → 上下文 + 增", dumpOps(ops), " :1:1:a|+:0:2:b");
    }
}

// diffLineOps：行号语义 / 与 diffLines 口径一致 / 超大输入返回空。
static void testDiffOpsLineNumbers() {
    // 行号语义：删除行 old_line 有值 new_line=0；新增行反之
    {
        auto ops = memoc::util::diffLineOps("a\n", "b\n");
        check("删除行 old_line=1/new_line=0", ops.size() > 0 && ops[0].kind == '-' &&
              ops[0].old_line == 1 && ops[0].new_line == 0);
        check("新增行 old_line=0/new_line=1", ops.size() > 1 && ops[1].kind == '+' &&
              ops[1].old_line == 0 && ops[1].new_line == 1);
        check("替换的顺序是先删后增", ops.size() == 2 && ops[0].kind == '-' && ops[1].kind == '+');
    }
    // 与 diffLines 的增删行数口径一致
    {
        const std::string before = "a\nb\nc\nd\n";
        const std::string after = "a\nX\nc\nd\ne\n";
        auto ops = memoc::util::diffLineOps(before, after);
        auto d = memoc::util::diffLines(before, after);
        check("增删行数与 diffLines 一致",
              countKind(ops, '+') == d.added && countKind(ops, '-') == d.removed);
    }
    // 超大输入 → 返回空（不 OOM、不编造）
    {
        std::string big;
        for (int i = 0; i < 5000; ++i) big += "line\n";
        std::string big2 = big;
        big2 += "extra\n";
        auto ops = memoc::util::diffLineOps(big, big2);
        check("超大输入 → 空数组（退回只报增删行数）", ops.empty());
    }
}

static void testDiffOps() {
    std::printf("=== 1 diffLineOps 逐行操作 ===\n");
    testDiffOpsBasics();
    testDiffOpsLineNumbers();
}

static void testGroupHunks() {
    std::printf("=== 2 groupLineHunks 分组 ===\n");

    // 单处改动 → 1 个 hunk
    {
        auto ops = memoc::util::diffLineOps("a\nb\nc\n", "a\nX\nc\n");
        auto hs = memoc::util::groupLineHunks(ops, 3);
        check("单处改动 → 1 个 hunk", hs.size() == 1, "⇒ 实际 " + std::to_string(hs.size()));
        if (!hs.empty()) {
            check("hunk 含上下文（a/X/c 共 4 行）", hs[0].lines.size() == 4,
                  "⇒ 实际 " + std::to_string(hs[0].lines.size()));
            check("hunk 旧起始行号", hs[0].old_start == 1);
            check("hunk 新起始行号", hs[0].new_start == 1);
        }
    }
    // 相距很远的两处改动 → 2 个 hunk
    {
        std::string before;
        std::string after;
        for (int i = 0; i < 40; ++i) {
            before += "l" + std::to_string(i) + "\n";
            after += (i == 3 || i == 30) ? ("X" + std::to_string(i) + "\n")
                                         : ("l" + std::to_string(i) + "\n");
        }
        auto ops = memoc::util::diffLineOps(before, after);
        auto hs = memoc::util::groupLineHunks(ops, 3);
        check("相隔很远的两处改动 → 2 个 hunk", hs.size() == 2,
              "⇒ 实际 " + std::to_string(hs.size()));
    }
    // context=0 → 只留改动行
    {
        auto ops = memoc::util::diffLineOps("a\nb\nc\n", "a\nX\nc\n");
        auto hs = memoc::util::groupLineHunks(ops, 0);
        check("context=0 → 只留改动行 2 行",
              !hs.empty() && hs[0].lines.size() == 2,
              "⇒ 实际 " + std::to_string(hs.empty() ? 0 : hs[0].lines.size()));
    }
    // 无改动 → 没有 hunk
    {
        auto ops = memoc::util::diffLineOps("a\n", "a\n");
        check("无改动 → 无 hunk", memoc::util::groupLineHunks(ops, 3).empty());
    }
}

// ---------------- UTF-8 字符计数 ----------------

// 写文件工具的回执要报「字数」（中文语境），光给字节数模型只能自己起 shell 去数
// ⇒ 反复重写同一份文件直到数对（实测 9 次 file_write）。这里钉住计数口径。
static void testCharCount() {
    std::printf("=== 3 UTF-8 字符计数（字数口径）===\n");

    check("空串 → 0 字符", memoc::util::utf8CharCount("") == 0);
    check("空串 → 0 非空白字符", memoc::util::utf8NonSpaceCharCount("") == 0);

    check("ASCII 3 字符", memoc::util::utf8CharCount("abc") == 3);
    check("ASCII 3 非空白字符", memoc::util::utf8NonSpaceCharCount("abc") == 3);

    check("中文「你好」= 2 字符（不是 6 字节）", memoc::util::utf8CharCount("你好") == 2);
    check("中文「你好」= 2 非空白字符", memoc::util::utf8NonSpaceCharCount("你好") == 2);

    check("混合 a你 b = 4 字符", memoc::util::utf8CharCount("a你 b") == 4);
    check("混合 a你 b = 3 非空白字符（空格不算）", memoc::util::utf8NonSpaceCharCount("a你 b") == 3);

    check("换行+制表算字符", memoc::util::utf8CharCount("a\n\tb") == 4);
    check("换行+制表不算非空白", memoc::util::utf8NonSpaceCharCount("a\n\tb") == 2);

    // 非法字节：按 1 个字符算，不崩、不漏计。
    const std::string bad("\xFF\xFE", 2);
    check("非法字节 → 2 字符（不崩）", memoc::util::utf8CharCount(bad) == 2);
    check("非法字节 → 2 非空白字符", memoc::util::utf8NonSpaceCharCount(bad) == 2);
}

// 工具说明强制策略：skip / error / warn / required=false 四种动作。
static void testDescPolicyActions() {
    std::vector<ToolDef> tools = {
        {"good", "读取文件内容", "{}"},
        {"empty", "", "{}"},
        {"short", "读", "{}"},
    };

    ToolDescPolicy p;
    p.required = true;
    p.min_len = 4;
    p.action = ToolDescAction::Skip;

    auto r = agent::infra::applyToolDescPolicy(tools, p);
    check("2 个违规（空 / 过短）", r.violations.size() == 2,
          "⇒ 实际 " + std::to_string(r.violations.size()));
    check("skip → 不合规的工具被剔除，只剩 1 个", r.tools.size() == 1,
          "⇒ 实际 " + std::to_string(r.tools.size()));
    if (!r.tools.empty()) check("留下的是合规工具", r.tools[0].name == "good");
    check("skip 不算错误", !r.has_error);

    // error：保留工具但置错误位
    p.action = ToolDescAction::Error;
    auto r2 = agent::infra::applyToolDescPolicy(tools, p);
    check("error → has_error=true", r2.has_error);
    check("error → 工具全部保留", r2.tools.size() == 3);

    // warn：保留并补兜底说明
    p.action = ToolDescAction::Warn;
    auto r3 = agent::infra::applyToolDescPolicy(tools, p);
    check("warn → 工具全部保留", r3.tools.size() == 3);
    bool hasFallback = false;
    for (const auto& t : r3.tools) {
        if (t.name == "empty" && t.description.find("未提供说明") != std::string::npos) {
            hasFallback = true;
        }
    }
    check("warn → 空说明补上兜底文案", hasFallback);

    // required=false：整个检查关闭
    p.required = false;
    auto r4 = agent::infra::applyToolDescPolicy(tools, p);
    check("required=false → 不记违规", r4.violations.empty());
    check("required=false → 工具原样保留", r4.tools.size() == 3);
}

// 工具说明强制策略：中文按字符数算（不是字节数）。
static void testDescPolicyCharCount() {
    // 中文按字符数算（不是字节数）：「读文件」3 字 < 4 ⇒ 违规
    {
        std::vector<ToolDef> one = {{"f", "读文件", "{}"}};
        ToolDescPolicy q;
        q.required = true;
        q.min_len = 4;
        auto rr = agent::infra::applyToolDescPolicy(one, q);
        check("中文按字符数判定（3 字 < 4 → 违规）", rr.violations.size() == 1);
    }
}

static void testDescPolicy() {
    std::printf("=== 4 工具说明强制策略 ===\n");
    testDescPolicyActions();
    testDescPolicyCharCount();
}

int main() {
    std::printf("tool_diff_test —— 逐行 diff 内核 + 工具说明强制策略\n");
    testDiffOps();
    testGroupHunks();
    testCharCount();
    testDescPolicy();
    std::printf("\n%d PASS / %d FAIL\n", g_pass, g_fail);
    return g_fail > 0 ? 1 : 0;
}