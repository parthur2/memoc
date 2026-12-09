// model/register/toast_log/toast_log_model.h —— ToastLogModel（针对 registry.db.toast_log 表）
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/toast_log.h"

namespace agent::storage::model {

/// 提示/事件日志的读写（registry.db.toast_log）。
/// 🔴 这张表是全局的：提示与项目/会话无关 ⇒ 放 registry 而不是 project 库。
class ToastLogModel {
private:
    friend class RegisterModels;
    explicit ToastLogModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    /// 落一条日志；返回新行 id（<=0 = 失败，原因写进 err）。
    /// 参数：source/category/level = 分类维度；message = 正文；extra = 附加 JSON 文本。
    long long append(std::string_view source, std::string_view category,
                     std::string_view level, std::string_view message,
                     std::string_view extra, std::string* err);
    /// 最近 N 条（按 id 倒序 = 新的在前）；limit <= 0 = 不限。
    std::vector<entity::ToastLogRow> listRecent(int limit, std::string* err);
    /// 按分类取最近 N 条（category 为空 = 不过滤）；按 id 倒序。
    std::vector<entity::ToastLogRow> listByCategory(std::string_view category, int limit,
                                                     std::string* err);
    /// 总行数（-1 = 查询失败）。
    long long count(std::string* err);
    /// 只保留最近 keep 行（防无限增长）；keep <= 0 = 不删。返回删除后的总行数。
    long long trim(int keep, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model
