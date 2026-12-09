// model/entity/config.h —— ConfigRow / CfgTable / CfgDiag 实体
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

enum class CfgTable { Base, Agent };

struct ConfigRow {
    long long   id = 0;
    std::string keypath;
    std::string keyname;
    std::string desc;
    std::string val;
    long long   createtime = 0;
    long long   lastupdate = 0;
    std::string fullKey() const { return keypath + "." + keyname; }

    static ConfigRow fromRawRow(const db::RawRow& r);
};

struct CfgDiag {
    std::string source;
    std::vector<std::string> present;
    std::vector<std::string> clamped;
    std::vector<std::string> invalid;
};

}  // namespace agent::storage::model::entity