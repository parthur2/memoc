// yaml_mini_test.cpp —— yaml 解析器（yaml_mini.h）的契约测试。
// 钉死五件事：①正常 yaml 解析正确 ②**列表项/块标量缩进错位时不丢数据、不吞后续文档**
//            ③**缩进错位必须报出诊断**（不能静默）④正常 yaml **零误报** ⑤占位符不丢。
#include "utils/support/yaml_mini.h"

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

// 取数组项并拼成 "a|b|c"。
std::string joinArr(const agent::YamlValue& v, const char* key) {
    const agent::YamlValue* a = v.get(key);
    if (!a || !a->isArray()) return "<不是数组>";
    std::string out;
    for (size_t i = 0; i < a->arr.size(); ++i) {
        if (i) out += "|";
        out += a->arr[i].strOr("?");
    }
    return out;
}

bool hasKey(const agent::YamlValue& v, const char* key) {
    return v.get(key) != nullptr;
}

// ---- A. 正常 yaml ----
void testNormal() {
    std::printf("--- A. 正常 yaml ---\n");
    const std::string y =
        "name: scheduler\n"
        "allowed_tools:\n"
        "  - file_read\n"
        "  - file_write\n"
        "prompt: hello\n"
        "resultsummary: true\n";
    agent::YamlValue v = agent::yaml_parse(y);
    check(v.isMap(), "A1 顶层是 Map");
    checkEq(joinArr(v, "allowed_tools"), "file_read|file_write", "A2 列表项正确");
    checkEq(v.get("name")->strOr(""), "scheduler", "A3 标量正确");
    checkEq(v.get("prompt")->strOr(""), "hello", "A4 顶层键都在");
    check(v.get("resultsummary")->boolOr(false), "A5 布尔值正确");
    agent::yaml_mini_detail::Diag d;
    agent::yaml_parse(y, &d);
    check(d.message.empty(), "A6 正常 yaml **零误报**（诊断为空）");
}

// ---- B. 列表项缩进顶格（写错）----
void testMisindentKeepsData() {
    std::printf("--- B. 列表项缩进顶格：数据不丢 + 后续文档不吞 ---\n");
    const std::string y =
        "allowed_tools:\n"
        "  - file_read\n"
        "- file_delete\n"
        "prompt: hello\n"
        "resultsummary: true\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    checkEq(joinArr(v, "allowed_tools"), "file_read|file_delete",
            "B1 顶格列表项仍被收进数组（工具没消失）");
    check(hasKey(v, "prompt"), "B2 后续顶层键 prompt 没被吞掉");
    check(hasKey(v, "resultsummary"), "B3 后续顶层键 resultsummary 没被吞掉");
    check(!d.message.empty(), "B4 缩进错位报出了诊断（不是静默）");
    check(d.lineno > 0, "B5 诊断带行号");
}

// ---- C. 列表项缩进比同级更深（写错）----
void testMisindentDeeper() {
    std::printf("--- C. 列表项缩进更深：数据不丢 + 报诊断 ---\n");
    const std::string y =
        "allowed_tools:\n"
        "  - file_read\n"
        "    - file_delete\n"
        "prompt: hello\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    checkEq(joinArr(v, "allowed_tools"), "file_read|file_delete",
            "C1 缩进更深的列表项也收进来了（数据不丢）");
    check(hasKey(v, "prompt"), "C2 后续顶层键没被吞");
    check(!d.message.empty(), "C3 缩进不齐报出了诊断");
}

// ---- D. 列表后跟同级键：不能把同级键当列表项 ----
void testListEndsAtSiblingKey() {
    std::printf("--- D. 列表后跟同级键：数组正常结束 ---\n");
    const std::string y =
        "allowed_tools:\n"
        "  - file_read\n"
        "prompt: hello\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    checkEq(joinArr(v, "allowed_tools"), "file_read", "D1 数组只含列表项（同级键不混进来）");
    checkEq(v.get("prompt")->strOr(""), "hello", "D2 同级键值正确");
    check(d.message.empty(), "D3 正常写法零误报");
}

// ---- E. 嵌套映射与块标量 ----
void testNestedAndBlock() {
    std::printf("--- E. 嵌套映射 / 块标量 ---\n");
    const std::string y =
        "name: worker\n"
        "shell_commands:\n"
        "  windows: dir\n"
        "  linux: ls\n"
        "prompt: |-\n"
        "  ## 标题\n"
        "  正文\n"
        "resultsummary: true\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    const agent::YamlValue* sc = v.get("shell_commands");
    check(sc && sc->isMap() && sc->map.size() == 2, "E1 嵌套映射有 2 个键");
    check(sc && sc->get("windows") && sc->get("windows")->strOr("") == "dir", "E2 嵌套值正确");
    checkEq(v.get("prompt")->strOr(""), "## 标题\n正文", "E3 块标量正文（# 是内容）");
    check(hasKey(v, "resultsummary"), "E4 块标量之后的键没丢");
    check(d.message.empty(), "E5 正常写法零误报");
}

// ---- F. 注释 / 空行 / 列表项前的注释 ----
void testComments() {
    std::printf("--- F. 注释与空行 ---\n");
    const std::string y =
        "# 文件头注释\n"
        "allowed_tools:\n"
        "  # —— 分组 ——\n"
        "\n"
        "  - file_read\n"
        "  - file_delete\n"
        "prompt: hello\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    checkEq(joinArr(v, "allowed_tools"), "file_read|file_delete", "F1 列表项前的注释不影响解析");
    check(hasKey(v, "prompt"), "F2 后续键没丢");
    check(d.message.empty(), "F3 注释不误报");
}

// ---- G. 块标量被「顶格散文行」截断（2026-11-03 worker.yaml 真实事故形态）----
void testBlockScalarTruncated() {
    std::printf("--- G. 块标量被顶格散文行截断：报诊断 + 内容确实丢了 ---\n");
    const std::string y =
        "prompt: |-\n"
        "  第一段\n"
        "顶格的一行（缩进写错）\n"
        "  第二段含 {tools}\n"
        "resultsummary: true\n";
    agent::yaml_mini_detail::Diag d;
    agent::YamlValue v = agent::yaml_parse(y, &d);
    checkEq(v.get("prompt")->strOr(""), "第一段",
            "G1 块标量在顶格行处结束（后半段确实丢了 = 事故现场）");
    check(!d.message.empty(), "G2 块标量被截断报出了诊断（不是静默）");
    check(d.lineno == 3, "G3 诊断行号指向那一行顶格行（第 3 行）");
    const std::string y2 =
        "prompt: |-\n"
        "  正文\n"
        "# 顶层注释\n"
        "resultsummary: true\n";
    agent::yaml_mini_detail::Diag d2;
    agent::YamlValue v2 = agent::yaml_parse(y2, &d2);
    checkEq(v2.get("prompt")->strOr(""), "正文", "G4 块标量后跟顶层注释：正文正确结束");
    check(hasKey(v2, "resultsummary"), "G5 块标量后跟顶层注释：后面的键没丢");
    check(d2.message.empty(), "G6 块标量后跟**合法**结构行零误报");
}

}  // namespace

int main() {
    testNormal();
    testMisindentKeepsData();
    testMisindentDeeper();
    testListEndsAtSiblingKey();
    testNestedAndBlock();
    testComments();
    testBlockScalarTruncated();
    std::printf("\n%s  (PASS=%d FAIL=%d)\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
