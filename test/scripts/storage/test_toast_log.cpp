// test_toast_log.cpp —— registry.db.toast_log 落库链路自测（写/读/分类/裁剪/老库补表）
// 覆盖：建表与 schema_version、append 字段完整性、分类过滤、limit、count、trim、老库自动补表。
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "storage/db/db_types.h"
#include "storage/product/bridge/facade/storage.h"

namespace {

using agent::storage::Storage;
using agent::storage::model::entity::ToastLogRow;

int g_pass = 0;
int g_fail = 0;

/// 记一条断言结果（PASS 计数 +1 / FAIL 计数 +1）。
/// 参数：ok = 是否通过；name = 用例名；detail = 失败详情（可空）。
void check(bool ok, const std::string& name, const std::string& detail = std::string()) {
    if (ok) {
        ++g_pass;
        std::printf("[PASS] %s\n", name.c_str());
        return;
    }
    ++g_fail;
    std::printf("[FAIL] %s : %s\n", name.c_str(), detail.c_str());
}

/// registry.db 里是否存在某张表（查 sqlite_master）。
/// 参数：table = 表名。
bool tableExists(const std::string& table) {
    auto& db = Storage::instance().db().registry();
    std::string e;
    const auto rows = db.query(
        "SELECT name FROM sqlite_master WHERE type='table' AND name=?1",
        {agent::storage::db::Param::t(table)}, &e);
    return e.empty() && !rows.empty();
}

/// 读 meta 表里的 schema_version（读不到 = 空串）。
std::string schemaVersion() {
    std::string v;
    std::string e;
    if (!Storage::instance().metas().get("schema_version", &v, &e)) return std::string();
    return v;
}

/// 在结果集里按 id 找一行（找不到 = nullptr）。
/// 参数：rows = 查询结果；id = 目标行 id。
const ToastLogRow* findById(const std::vector<ToastLogRow>& rows, long long id) {
    for (const auto& r : rows) {
        if (r.id == id) return &r;
    }
    return nullptr;
}

/// 阶段一：建表 + schema_version + append 落库 + 读回 + 分类过滤 + limit + count。
/// 参数：root = 存储根目录。
void phaseWrite(const std::string& root) {
    std::string e;
    if (!Storage::instance().open(root, &e)) {
        check(false, "开库", e);
        return;
    }
    check(true, "开库");
    check(tableExists("toast_log"), "toast_log 表已建");
    check(schemaVersion() == "7", "schema_version = 7", "实际=" + schemaVersion());

    auto& store = Storage::instance().toastLogs();
    const long long id1 = store.append("ui", "toast", "info", "第一条提示", "", &e);
    const long long id2 = store.append("render", "render_crash", "error",
                                       "渲染进程已崩溃", "{\"browser\":1}", &e);
    const long long id3 = store.append("ui", "toast", "warn", "第三条提示", "", &e);
    check(id1 > 0 && id2 > id1 && id3 > id2, "append 返回自增 id",
          "id=" + std::to_string(id1) + "/" + std::to_string(id2) + "/" + std::to_string(id3));

    const auto all = store.listByCategory("", 0, &e);
    check(all.size() == 3, "全部查回 3 条", "实际=" + std::to_string(all.size()));
    check(!all.empty() && all.front().id == id3, "按 id 倒序（新的在前）");

    const auto crash = store.listByCategory("render_crash", 0, &e);
    check(crash.size() == 1 && crash.front().message == "渲染进程已崩溃", "分类过滤生效",
          "实际=" + std::to_string(crash.size()));

    const auto one = store.listByCategory("", 1, &e);
    check(one.size() == 1, "limit 生效", "实际=" + std::to_string(one.size()));

    const ToastLogRow* row = findById(all, id2);
    check(row && row->source == "render" && row->category == "render_crash" &&
              row->level == "error" && row->message == "渲染进程已崩溃" &&
              row->extra == "{\"browser\":1}" && row->ts > 0,
          "字段完整回读（source/category/level/message/extra/ts）");
    check(store.count(&e) == 3, "count = 3");
}

/// 阶段二：关库重开 ⇒ 数据仍在 ⇒ 证明真落盘（不是只在内存里）。
/// 参数：root = 存储根目录。
void phaseReopen(const std::string& root) {
    Storage::instance().close();
    std::string e;
    if (!Storage::instance().open(root, &e)) {
        check(false, "重开库", e);
        return;
    }
    check(true, "重开库");
    const auto rows = Storage::instance().toastLogs().listByCategory("", 0, &e);
    check(rows.size() == 3, "重开后数据仍在（已落盘）", "实际=" + std::to_string(rows.size()));
}

/// 阶段三：trim 裁剪 + 老库补表（删表并回退 schema_version 后重开）。
/// 参数：root = 存储根目录。
void phaseTrimAndLegacy(const std::string& root) {
    auto& store = Storage::instance().toastLogs();
    std::string e;
    check(store.count(&e) == 3, "裁剪前 count = 3");
    check(store.trim(2, &e) == 2, "trim(2) 后只剩 2 条");
    const auto rows = store.listByCategory("", 0, &e);
    check(rows.size() == 2 && rows.front().id > rows.back().id, "trim 保留的是最新 2 条");

    auto& db = Storage::instance().db().registry();
    db.execute("DROP TABLE IF EXISTS toast_log", {}, &e);
    db.execute("UPDATE meta SET v='6' WHERE k='schema_version'", {}, &e);
    check(!tableExists("toast_log"), "模拟老库：toast_log 表已删");

    Storage::instance().close();
    if (!Storage::instance().open(root, &e)) {
        check(false, "老库重开", e);
        return;
    }
    check(tableExists("toast_log"), "老库开库自动补表");
    check(schemaVersion() == "7", "老库开库 schema_version 升到 7", "实际=" + schemaVersion());
    const long long id = Storage::instance().toastLogs().append(
        "cli", "toast", "info", "老库补表后写入", "", &e);
    check(id > 0, "老库补表后可继续写入");
}

/// 阶段四：容量上限 —— 默认 1 万条；可配；超限自动删最旧的；开库也裁一次。
/// 参数：root = 存储根目录。
void phaseCapacity(const std::string& root) {
    std::string e;
    const int def = Storage::instance().toastLogs().maxRows(&e);
    check(def == 10000, "默认上限 = 10000", "实际=" + std::to_string(def));

    auto& cfg = Storage::instance().configs();
    const bool wrote = cfg.setRaw(agent::storage::model::entity::CfgTable::Base,
                                  "ui.toast_log", "max_rows", "5", "测试上限", &e);
    check(wrote, "上限配置项可写（base_config.ui.toast_log.max_rows）", e);
    check(Storage::instance().toastLogs().maxRows(&e) == 5, "上限读到 5");

    for (int i = 0; i < 8; ++i) {
        Storage::instance().toastLogs().append("ui", "toast", "info",
                                               "容量测试 " + std::to_string(i), "", &e);
    }
    const long long n = Storage::instance().toastLogs().count(&e);
    check(n == 5, "写入超过上限后自动裁剪到 5 条", "实际=" + std::to_string(n));
    const auto rows = Storage::instance().toastLogs().listByCategory("", 0, &e);
    check(rows.size() == 5 && rows.front().message == "容量测试 7", "裁剪保留的是最新 5 条");

    cfg.setRaw(agent::storage::model::entity::CfgTable::Base,
               "ui.toast_log", "max_rows", "3", "测试上限", &e);
    Storage::instance().close();
    if (!Storage::instance().open(root, &e)) {
        check(false, "重开库", e);
        return;
    }
    const long long after = Storage::instance().toastLogs().count(&e);
    check(after == 3, "开库时按上限裁剪到 3 条", "实际=" + std::to_string(after));
}

}  // namespace

int main(int argc, char** argv) {
    std::string root = (argc > 1) ? std::string(argv[1]) : std::string();
    if (root.empty()) {
        root = std::filesystem::temp_directory_path().string() + "/memoc_toast_log_selftest";
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    phaseWrite(root);
    phaseReopen(root);
    phaseTrimAndLegacy(root);
    phaseCapacity(root);

    Storage::instance().close();
    std::printf("\nTotal: %d/%d\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
