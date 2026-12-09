// model/entity/config.cpp —— ConfigRow 转换实现
#include "storage/model/entity/config.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ConfigRow ConfigRow::fromRawRow(const db::RawRow& r) {
    ConfigRow c;
    c.id         = std::atoll(r.get("id").c_str());
    c.keypath    = r.get("keypath");
    c.keyname    = r.get("keyname");
    c.desc       = r.get("desc");
    c.val        = r.get("val");
    c.createtime = std::atoll(r.get("createtime").c_str());
    c.lastupdate = std::atoll(r.get("lastupdate").c_str());
    return c;
}

}  // namespace agent::storage::model::entity