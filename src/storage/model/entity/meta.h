// model/entity/meta.h —— registry.db.meta 表 (k/v) 行结构
// 对应 registry.db.meta 表(单 PK = k)。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

// meta 表行结构：key(string, PK) / value(string)
struct MetaEntity {
    std::string key;
    std::string value;
    MetaEntity() = default;
    MetaEntity(std::string k, std::string v) : key(std::move(k)), value(std::move(v)) {}
};

}  // namespace agent::storage::model::entity
