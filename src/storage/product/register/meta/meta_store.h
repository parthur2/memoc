// product/register/meta/meta_store.h —— registry.db.meta 表业务流程封装
// 单条 KV 读写 + 全表加载，业务语义薄（meta 是 KV 表）。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "storage/model/manager/model_manager.h"
#include "storage/model/register/meta/meta_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class MetaStore {
public:
    friend class ::agent::storage::Storage;
    explicit MetaStore(model::MetaModel& m) : model_(m) {}

    bool get(std::string_view key, std::string* out, std::string* err);
    bool set(std::string_view key, std::string_view value, std::string* err);
    std::vector<std::pair<std::string, std::string>> all();

private:
    model::MetaModel& model_;
    model::MetaModel& metaModel_() {
        return model::ModelManager::instance().metas();
    }
};

}  // namespace agent::storage::product
