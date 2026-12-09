// test_protocol_tag_filter.cpp —— 独立验证 `ProtocolTagFilter`（协议标签流式过滤）
// 与主工程解耦：直编 src/utils/support/protocol_tag_filter.cpp（零外部依赖）。
// 🔴 单独一套的理由:MiMo v2.6 flash 吐完整 <resultsummary> 块后仍残留闭标签 ⇒ 违反已声明契约。
#include "support/protocol_tag_filter.h"

#include <iostream>
#include <string>
#include <vector>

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

using memoc::util::ProtocolTagFilter;
using memoc::util::extractProtocolBlock;
using memoc::util::stripProtocolTags;

std::vector<std::string> tags() { return {"resultsummary"}; }

// ---- 1. 单片内的完整标签 ----
void test_single_chunk() {
    std::cout << "[1] 单片完整标签\n";
    ProtocolTagFilter f(tags());
    checkEq(f.feed("<resultsummary>abc</resultsummary>"), "abc", "标签剥掉、内容保留");
    checkEq(f.flush(), "", "收口无残留");

    ProtocolTagFilter f2(tags());
    checkEq(f2.feed("前<resultsummary>中</resultsummary>后"), "前中后", "标签夹在正文中间");
}

// ---- 2. **开标签**跨片 ----
void test_open_tag_split() {
    std::cout << "[2] 开标签跨片\n";
    ProtocolTagFilter f(tags());
    std::string out = f.feed("<resultsu");
    check(out.empty(), "开标签残片不吐（等下一段）");
    out += f.feed("mmary>正文");
    checkEq(out, "正文", "补全后只输出内容");
    checkEq(f.flush(), "", "收口无残留");
}

// ---- 3. 🔴 **闭标签**跨片（本次修的主场景）----
void test_close_tag_split() {
    std::cout << "[3] 闭标签跨片（回归锁）\n";
    // 形态①：去掉 '/' 后恰好等于标签名
    {
        ProtocolTagFilter f(tags());
        std::string out = f.feed("正文</resultsu");
        // 标签**之前**的正文照常吐，标签残片被扣住
        checkEq(out, "正文", "闭标签残片不吐（等下一段）");
        out += f.feed("mmary>");
        checkEq(out, "正文", "闭标签补全后不泄漏");
        checkEq(f.flush(), "", "收口无残留");
    }
    // 形态②：分片点正好落在 '<' 之后（rest = "</" ⇒ 去掉 '/' 后为空）
    {
        ProtocolTagFilter f(tags());
        std::string out = f.feed("正文<");
        checkEq(out, "正文", "'<' 单独一段时不吐");
        out += f.feed("/resultsummary>");
        checkEq(out, "正文", "'</' 跨片也不泄漏");
        checkEq(f.flush(), "", "收口无残留");
    }
    // 形态③：开标签与闭标签同时跨片
    {
        ProtocolTagFilter f(tags());
        std::string out = f.feed("a<result");
        out += f.feed("summary>b</resul");
        out += f.feed("tsummary>c");
        checkEq(out, "abc", "开闭标签都跨片时内容完整");
    }
}

// ---- 4. 正文里的 '<' **不能被吞** ----
void test_plain_less_than() {
    std::cout << "[4] 正文里的 '<'\n";
    {
        ProtocolTagFilter f(tags());
        checkEq(f.feed("a < b"), "a < b", "空格后的 '<' 保留");
    }
    {
        ProtocolTagFilter f(tags());
        checkEq(f.feed("2 < 3 and 4 >"), "2 < 3 and 4 >", "数学不等式保留");
    }
    {
        ProtocolTagFilter f(tags());
        std::string out = f.feed("x<");
        out += f.feed("y");
        out += f.flush();
        checkEq(out, "x<y", "跨片的普通 '<' 最终仍吐出");
    }
    {
        ProtocolTagFilter f(tags());
        std::string out = f.feed("x</");
        out += f.feed("y");
        out += f.flush();
        checkEq(out, "x</y", "跨片的 '</' 最终仍吐出");
    }
}

// ---- 5. 非白名单标签 ----
void test_not_whitelisted() {
    std::cout << "[5] 非白名单标签\n";
    ProtocolTagFilter f(tags());
    checkEq(f.feed("<div>x</div>"), "<div>x</div>", "非白名单标签原样输出");
    ProtocolTagFilter f2(tags());
    checkEq(f2.feed("<resultsummaryX>y</resultsummaryX>"), "<resultsummaryX>y</resultsummaryX>",
             "名字相近但不同的标签不被误吞");
}

// ---- 6. 大小写不敏感 ----
void test_case_insensitive() {
    std::cout << "[6] 大小写\n";
    ProtocolTagFilter f(tags());
    checkEq(f.feed("<RESULTSUMMARY>abc</RESULTSUMMARY>"), "abc", "大写标签被剥掉");
}

// ---- 7. 一次性接口 ----
void test_one_shot() {
    std::cout << "[7] 一次性接口\n";
    checkEq(stripProtocolTags("<resultsummary>abc</resultsummary>", tags()), "abc",
             "stripProtocolTags 剥标签留内容");
    checkEq(stripProtocolTags("没有标签", tags()), "没有标签", "无标签原样");
    checkEq(extractProtocolBlock("<resultsummary>abc</resultsummary>", "resultsummary"), "abc",
             "extractProtocolBlock 取块内容");
    checkEq(extractProtocolBlock("没有块", "resultsummary"), "", "没有块返回空串");
}

}  // namespace

int main() {
    std::cout << "=== protocol_tag_filter ===\n";
    test_single_chunk();
    test_open_tag_split();
    test_close_tag_split();
    test_plain_less_than();
    test_not_whitelisted();
    test_case_insensitive();
    test_one_shot();
    std::cout << "== " << g_pass << "/" << (g_pass + g_fail) << " PASS ==\n";
    if (g_fail > 0) {
        std::cout << "失败项：\n";
        std::cout << "  （见上面 [FAIL] 行）\n";
        return 1;
    }
    return 0;
}
