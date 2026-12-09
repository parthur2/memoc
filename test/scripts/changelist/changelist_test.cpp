// changelist_test.cpp —— 独立验证 messagelist.file_changes 的落库口径
// 被测对象 = src/midware/_util/changelist_xml.cpp(生产代码同一份字节,零外部依赖)。
// 覆盖:按文件唯一 / +/- 行数累加 / XML 形态 / 只读工具不算变更 / 空路径丢弃。
#include "changelist_xml.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

bool has(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

std::string countOf(const std::string& s, const std::string& sub) {
    size_t n = 0, p = 0;
    while ((p = s.find(sub, p)) != std::string::npos) { ++n; p += sub.size(); }
    return std::to_string(n);
}

using midware::buildChangelistXml;
using midware::FileChangeItem;
using midware::isFileMutatingAction;

FileChangeItem mk(const std::string& action, const std::string& path,
                  int add, int del, bool ok = true) {
    FileChangeItem it;
    it.action = action;
    it.path = path;
    it.add_lines = add;
    it.del_lines = del;
    it.ok = ok;
    it.bytes_after = 2048;
    it.last_update = "2026-10-20 10:30";
    it.duration_ms = 15;
    return it;
}

// ---- 1. 哪些工具算「会改文件」 ----
void test_mutating_filter() {
    std::cout << "[1] 只读工具不算变更\n";
    check(isFileMutatingAction("file_write"), "file_write 算改文件");
    check(isFileMutatingAction("file_edit"), "file_edit 算改文件");
    check(isFileMutatingAction("file_mcp_custom"), "file_* 的 MCP 工具算改文件");
    check(!isFileMutatingAction("file_read"), "file_read 不算改文件");
    check(!isFileMutatingAction("file_read_ex"), "file_read_* 不算改文件");
    check(!isFileMutatingAction("shell"), "shell 不算改文件");
    check(!isFileMutatingAction("read"), "read 不算改文件");
    check(!isFileMutatingAction(""), "空串不算改文件");
}

// ---- 2. XML 形态(照旧框架) ----
void test_xml_shape() {
    std::cout << "[2] <filechange> XML 形态\n";
    const std::string xml = buildChangelistXml({mk("file_write", "./todo.html", 22, 1)});
    check(has(xml, "<changelist>") && has(xml, "</changelist>"), "有 <changelist> 包裹", xml);
    check(has(xml, "action=file_write"), "有 action", xml);
    check(has(xml, "ok=true"), "有 ok", xml);
    check(has(xml, "lastupdate=\"2026-10-20 10:30\""), "lastupdate 带引号", xml);
    check(has(xml, "size=2kb"), "size 按旧框架口径取整 KB", xml);
    check(has(xml, "addlines=22"), "有 addlines", xml);
    check(has(xml, "removelines=1"), "有 removelines", xml);
    check(has(xml, "ms=15"), "有 ms", xml);
    check(has(xml, ">./todo.html</filechange>"), "路径是标签正文", xml);
}

// ---- 3. 按文件唯一:同一文件多次修改只出一行,增删行数累加 ----
void test_unique_by_file() {
    std::cout << "[3] 按文件唯一 + 行数累加\n";
    const std::string xml = buildChangelistXml({
        mk("file_write", "./todo.html", 22, 1),
        mk("file_edit",  "./todo.html", 3, 2),
        mk("file_write", "./todo.css", 40, 0),
    });
    check(countOf(xml, "<filechange") == "2", "同一文件只出一行(共 2 个 filechange)", xml);
    check(has(xml, "addlines=25"), "todo.html 的新增行数累加 22+3=25", xml);
    check(has(xml, "removelines=3"), "todo.html 的删除行数累加 1+2=3", xml);
    check(has(xml, "addlines=40"), "todo.css 行数不被污染", xml);
}

// ---- 4. 路径大小写/分隔符归一(Windows 盘符不敏感) ----
void test_path_normalize() {
    std::cout << "[4] 路径归一\n";
    const std::string xml = buildChangelistXml({
        mk("file_write", "D:/Proj/Todo.html", 1, 0),
        mk("file_edit",  "d:\\proj\\todo.html", 2, 0),
    });
    check(countOf(xml, "<filechange") == "1", "大小写/分隔符不同视为同一文件", xml);
    check(has(xml, "addlines=3"), "归一后行数仍累加", xml);
}

// ---- 5. 空路径丢弃(参数 JSON 坏掉时不该落一条假变更) ----
void test_empty_path_dropped() {
    std::cout << "[5] 空路径丢弃\n";
    const std::string xml = buildChangelistXml({
        mk("file_write", "", 0, 0),
        mk("file_write", "./ok.html", 5, 0),
    });
    check(countOf(xml, "<filechange") == "1", "空路径条目被丢弃", xml);
    check(has(xml, "./ok.html"), "正常条目保留", xml);
}

// ---- 6. 空集合也要给占位 ----
void test_empty_items() {
    std::cout << "[6] 空集合占位\n";
    const std::string xml = buildChangelistXml({});
    check(has(xml, "<changelist>") && has(xml, "</changelist>"), "空集合给占位", xml);
    check(countOf(xml, "<filechange") == "0", "空集合没有 filechange", xml);
}

}  // namespace

int main() {
    std::cout << "==== changelist_test ====\n";
    test_mutating_filter();
    test_xml_shape();
    test_unique_by_file();
    test_path_normalize();
    test_empty_path_dropped();
    test_empty_items();
    std::cout << "================================\n";
    std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
