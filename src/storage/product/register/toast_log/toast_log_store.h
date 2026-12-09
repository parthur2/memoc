// product/register/toast_log/toast_log_store.h —— 提示/事件日志业务流程封装
// 业务规则：界面提示与系统事件（渲染进程崩溃/恢复）统一落 registry.db.toast_log；
//           容量有上限（默认 1 万条），超过自动删除最旧的（保留最新 N 条）。
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/model/entity/toast_log.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/register/config/config_model.h"
#include "storage/model/register/toast_log/toast_log_model.h"
#include "storage/product/register/config/config_store.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ToastLogStore {
public:
    friend class ::agent::storage::Storage;
    explicit ToastLogStore(model::ToastLogModel& m, ConfigStore& cfg)
        : model_(m), cfg_(cfg) {}

    /// 落一条日志；写入后**自动裁剪到容量上限**（超出的删最旧的）。
    /// 参数：source/category/level = 分类维度；message = 正文；extra = 附加 JSON 文本。
    long long append(std::string_view source, std::string_view category,
                     std::string_view level, std::string_view message,
                     std::string_view extra, std::string* err);
    /// 最近 N 条（新的在前）；limit <= 0 = 不限。
    std::vector<model::entity::ToastLogRow> listRecent(int limit, std::string* err);
    /// 按分类取最近 N 条（category 为空 = 不过滤）。
    std::vector<model::entity::ToastLogRow> listByCategory(std::string_view category, int limit,
                                                            std::string* err);
    /// 总行数（-1 = 查询失败）。
    long long count(std::string* err);
    /// 只保留最近 keep 行（防无限增长）；keep <= 0 = 不删。返回删除后的总行数。
    long long trim(int keep, std::string* err);

    /// 当前容量上限（行数）：base_config 的 ui.toast_log.max_rows，缺失/非法 ⇒ 默认 1 万。
    int maxRows(std::string* err);
    /// 按当前上限裁剪（超限才动）；返回裁剪后的总行数。
    long long trimToLimit(std::string* err);

private:
    model::ToastLogModel& model_;
    ConfigStore& cfg_;
};

}  // namespace agent::storage::product
