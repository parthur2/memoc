// model/register/meta/meta_model.h —— MetaModel（针对 registry.db.meta 表 k/v）
// 提供单条 key 读/写、全表 all()、批量 set 的 SQL 封装。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "storage/db/db_manager.h"

namespace agent::storage::model {

class MetaModel {
private:
    friend class RegisterModels;
    explicit MetaModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    bool get(std::string_view key, std::string* out, std::string* err);
    bool set(std::string_view key, std::string_view value, std::string* err);
    std::vector<std::pair<std::string, std::string>> all();

private:
    db::DbManager& mgr_;
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model
