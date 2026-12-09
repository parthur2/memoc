// section_parse_test.cpp —— 独立验证 `<section tp=*>` 协议块解析核心
// 与主工程解耦:直接编 src/utils/support/section_text.cpp + src/midware/_util/section_util.cpp。
// 覆盖:XML 形态 / JSON 形态 / ```json 代码围栏 / 剥除 / 标题抽取 / 步骤清单。
#include "support/section_text.h"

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

using memoc::util::section::parseAll;
using memoc::util::section::parseTaskSteps;
using memoc::util::section::parseTitle;
using memoc::util::section::stripAll;

// ---- 1. 空 / 无 section 输入 ----
void test_empty() {
    std::cout << "[1] 空输入\n";
    check(parseAll("").empty(), "空串无块");
    check(parseAll("普通正文没有标签").empty(), "无标签无块");
    checkEq(stripAll("普通正文没有标签"), "普通正文没有标签", "strip 保留纯正文");
}

// ---- 2. tp 属性 ----
void test_tp_attr() {
    std::cout << "[2] tp 属性\n";
    const std::string xml = "<section tp=tasksteps></section>";
    auto blocks = parseAll(xml);
    check(blocks.size() == 1, "识别到 1 个块");
    if (blocks.empty()) return;
    checkEq(blocks[0].tp, "tasksteps", "tp=tasksteps");
    check(parseAll("<section foo=1></section>").empty(), "无 tp 的块不识别");
    check(parseAll("<sectionfoo>bar</sectionfoo>").empty(), "<sectionfoo> 不误匹配");
}

// ---- 3. step 属性(index / title / description / status) ----
void test_steps() {
    std::cout << "[3] step 属性\n";
    const std::string xml =
        "<section tp=tasksteps>"
        "<step index=1 title=检查需求 description=看一下代码 status=done></step>"
        "<step index=2 title=实现需求 description=写代码 status=running></step>"
        "</section>";
    auto blocks = parseAll(xml);
    check(blocks.size() == 1, "1 个块");
    if (blocks.empty() || blocks[0].steps.size() != 2) {
        check(false, "2 个 step");
        return;
    }
    check(blocks[0].steps.size() == 2, "2 个 step");
    check(blocks[0].steps[0].index == 1, "step0.index == 1");
    checkEq(blocks[0].steps[0].title, "检查需求", "step0.title");
    checkEq(blocks[0].steps[0].description, "看一下代码", "step0.description");
    checkEq(blocks[0].steps[0].status, "done", "step0.status");
    checkEq(blocks[0].steps[1].status, "running", "step1.status");
}

// ---- 4. raw 归一后与原文逐字节一致 ----
void test_raw() {
    std::cout << "[4] raw 回写\n";
    const std::string xml = "<section tp=tasksteps><step index=1 title=A></step></section>";
    auto blocks = parseAll(xml);
    check(blocks.size() == 1, "1 个块");
    if (blocks.empty()) return;
    checkEq(blocks[0].raw, xml, "raw 与原文逐字节一致");
}

// ---- 5. 未闭合块:不识别、不剥离 ----
void test_unclosed() {
    std::cout << "[5] 未闭合块\n";
    const std::string bad = "<section tp=tasksteps><step index=1 title=A></step>";
    check(parseAll(bad).empty(), "未闭合不识别");
    checkEq(stripAll(bad), bad, "未闭合原文保留");
}

// ---- 6. 多块 ----
void test_multi() {
    std::cout << "[6] 多块\n";
    const std::string xml =
        "前文<section tp=tasksteps><step index=1 title=A></step></section>"
        "中段<section tp=other></section>后文";
    auto blocks = parseAll(xml);
    check(blocks.size() == 2, "2 个块");
    if (blocks.size() != 2) return;
    checkEq(blocks[0].tp, "tasksteps", "块0.tp");
    checkEq(blocks[1].tp, "other", "块1.tp");
}

// ---- 7. parseTaskSteps 只取 tasksteps ----
void test_tasksteps_pick() {
    std::cout << "[7] parseTaskSteps\n";
    const std::string xml = "<section tp=other></section><section tp=tasksteps></section>";
    auto blk = parseTaskSteps(xml);
    checkEq(blk.tp, "tasksteps", "取到 tasksteps 块");
    auto none = parseTaskSteps("<section tp=other></section>");
    check(none.tp.empty(), "没有 tasksteps 时返回空块");
}

// ---- 8. stripAll 剥离识别成功的块 ----
void test_strip() {
    std::cout << "[8] strip\n";
    const std::string xml =
        "正文A<section tp=tasksteps><step index=1 title=A></step></section>正文B";
    checkEq(stripAll(xml), "正文A正文B", "识别块被剥离,正文保留");
    const std::string noTp = "正文A<section foo=1></section>正文B";
    checkEq(stripAll(noTp), noTp, "无 tp 块原文保留");
}

// ---- 9. JSON 形态(与 XML 等价) ----
void test_json_form() {
    std::cout << "[9] JSON 形态\n";
    const std::string json =
        "{\"section\":\"tasksteps\",\"steps\":["
        "{\"index\":1,\"title\":\"检查需求\",\"description\":\"看一下代码\",\"status\":\"done\"},"
        "{\"index\":2,\"title\":\"实现需求\",\"description\":\"写代码\",\"status\":\"running\"}]}";
    auto blocks = parseAll(json);
    check(blocks.size() == 1, "JSON 块被识别");
    if (blocks.size() != 1) return;
    checkEq(blocks[0].tp, "tasksteps", "JSON tp=tasksteps");
    check(blocks[0].steps.size() == 2, "JSON 2 个 step");
    if (blocks[0].steps.size() != 2) return;
    check(blocks[0].steps[0].index == 1, "JSON step0.index");
    checkEq(blocks[0].steps[0].title, "检查需求", "JSON step0.title");
    checkEq(blocks[0].steps[0].description, "看一下代码", "JSON step0.description");
    checkEq(blocks[0].steps[0].status, "done", "JSON step0.status");
    // 归一后的 raw 是 XML 形态(消费方只认一种)
    check(blocks[0].raw.rfind("<section tp=tasksteps>", 0) == 0, "JSON 归一成 XML");
    check(blocks[0].raw.find("<step index=1 title=检查需求") != std::string::npos,
          "归一 XML 里 step 属性齐全");
    // 正文里的普通 JSON 不能被误吞
    check(parseAll("{\"foo\":1}").empty(), "非协议 JSON 不误吞");
}

// ---- 10. ```json 代码围栏里的 section ----
void test_json_fence() {
    std::cout << "[10] ```json 围栏\n";
    const std::string fenced =
        "结论文字\n```json\n{\"section\":\"tasksteps\",\"steps\":[{\"index\":1,"
        "\"title\":\"A\",\"status\":\"done\"}]}\n```\n尾部文字";
    auto blocks = parseAll(fenced);
    check(blocks.size() == 1, "围栏里的 JSON 块被识别");
    if (blocks.empty()) return;
    checkEq(blocks[0].tp, "tasksteps", "围栏里的 tp");
    check(blocks[0].steps.size() == 1, "围栏里的 step");
    // 剥除:围栏标记 + 块 一起剥掉,围栏外正文保留
    const std::string stripped = stripAll(fenced);
    check(stripped.find("```") == std::string::npos, "围栏标记被剥掉");
    check(stripped.find("\"section\"") == std::string::npos, "JSON 块被剥掉");
    check(stripped.find("结论文字") != std::string::npos, "正文保留");
    check(stripped.find("尾部文字") != std::string::npos, "尾部正文保留");
    // 普通代码围栏(不含协议块)必须保留
    const std::string code = "正文\n```cpp\nint main(){}\n```\n";
    checkEq(stripAll(code), code, "普通代码围栏原样保留");
}

// ---- 11. 标题抽取(XML / JSON 两种形态) ----
void test_title() {
    std::cout << "[11] 标题抽取\n";
    checkEq(parseTitle("<section tp=settitle title=我的标题></section>"), "我的标题",
          "XML 形态标题");
    checkEq(parseTitle("{\"section\":\"settitle\",\"title\":\"我的标题\"}"), "我的标题",
          "JSON 形态标题");
    checkEq(parseTitle("```json\n{\"section\":\"settitle\",\"title\":\"围栏标题\"}\n```"),
          "围栏标题", "围栏里的 JSON 标题");
    check(parseTitle("正文没有标题块").empty(), "没有标题块 → 空串");
}

// ---- 12. extractAll:落 roundlist.section 用的归一原文 ----
void test_extract_all() {
    std::cout << "[12] extractAll\n";
    const std::string text =
        "正文<section tp=tasksteps><step index=1 title=A></step></section>"
        "{\"section\":\"settitle\",\"title\":\"T\"}";
    const std::string all = memoc::util::section::extractAll(text);
    check(all.find("<section tp=tasksteps>") != std::string::npos, "含 tasksteps 块");
    check(all.find("<section tp=settitle title=T>") != std::string::npos, "含 settitle 块");
    check(all.find("正文") == std::string::npos, "不含正文");
}

}  // namespace

int main() {
    std::cout << "=== section_parse_test(utils/support::section_text)===\n";
    test_empty();
    test_tp_attr();
    test_steps();
    test_raw();
    test_unclosed();
    test_multi();
    test_tasksteps_pick();
    test_strip();
    test_json_form();
    test_json_fence();
    test_title();
    test_extract_all();
    std::cout << "----------\n";
    std::cout << "Total: " << (g_pass + g_fail) << "  pass=" << g_pass << "  fail=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
