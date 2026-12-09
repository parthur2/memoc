// text_replace_test —— 文本替换内核（统计出现次数 / 全部替换）的独立单测。
// 被测对象：memoc::util::countOccurrences / replaceAllOccurrences（src/utils/support/text_replace.h）。
// 断言：每项独立 PASS/FAIL，任一 FAIL → 退出码 1。
#include "support/text_replace.h"

#include <cstdio>
#include <string>

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

}  // namespace

// 出现次数：不重叠计数；空 needle 记 0。
static void testCount() {
    check(memoc::util::countOccurrences("abcabc", "abc") == 2, "出现 2 次");
    check(memoc::util::countOccurrences("abcabc", "xyz") == 0, "不出现 ⇒ 0 次");
    check(memoc::util::countOccurrences("abc", "abc") == 1, "出现 1 次");
    check(memoc::util::countOccurrences("aaaa", "aa") == 2, "不重叠计数（aaaa 里的 aa 算 2 次）");
    check(memoc::util::countOccurrences("abc", "") == 0, "空 needle ⇒ 0 次");
    check(memoc::util::countOccurrences("", "abc") == 0, "空文本 ⇒ 0 次");
    check(memoc::util::countOccurrences("a\nb\nc", "\n") == 2, "换行也算出现");
}

// 全部替换：所有出现都被换掉，命中数正确。
static void testReplaceAll() {
    std::string s = "x1x2x";
    std::size_t n = 0;
    bool hit = memoc::util::replaceAllOccurrences(&s, "x", "y", &n);
    check(hit && n == 3, "3 处全替换 ⇒ 命中数 3");
    check(s == "y1y2y", "所有出现都被替换", s);

    s = "keep";
    n = 0;
    hit = memoc::util::replaceAllOccurrences(&s, "zzz", "y", &n);
    check(!hit && n == 0 && s == "keep", "没命中 ⇒ 原样不动", s);
}

// 替换串为空 / 替换串含 needle 前缀 ⇒ 不能死循环、结果正确。
static void testReplaceEdge() {
    std::string s = "aXbXc";
    std::size_t n = 0;
    memoc::util::replaceAllOccurrences(&s, "X", "", &n);
    check(n == 2 && s == "abc", "替换成空串 ⇒ 删掉所有出现", s);

    s = "aa";
    n = 0;
    memoc::util::replaceAllOccurrences(&s, "a", "aa", &n);
    check(n == 2 && s == "aaaa", "替换串含 needle ⇒ 按原串长度推进（不死循环）", s);

    s = "x";
    n = 0;
    memoc::util::replaceAllOccurrences(&s, "", "y", &n);
    check(n == 0 && s == "x", "空 needle ⇒ 不替换（不当成无限匹配）", s);
}

int main() {
    testCount();
    testReplaceAll();
    testReplaceEdge();
    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}
