// product/bridge/midware_api/config_crud_api.h —— midware 侧 config CRUD
// midware 侧 config CRUD(base_config / agent_config,替代旧 ConfigStore)。
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/model/entity/config.h"

namespace agent::storage::product::bridge {

enum class CfgTableApi { Base, Agent };

class ConfigCrudApi {
public:
    static ConfigCrudApi& instance();

    bool ensureSchema(std::string* err);

    std::string getStr(CfgTableApi t, const std::string& keypath, const std::string& keyname,
                       const std::string& def);
    int         getInt(CfgTableApi t, const std::string& keypath, const std::string& keyname, int def);
    bool        getBool(CfgTableApi t, const std::string& keypath, const std::string& keyname, bool def);

    bool setRaw(CfgTableApi t, const std::string& keypath, const std::string& keyname,
                const std::string& val, const std::string& desc, std::string* err);

    std::vector<std::string> listPrefix(CfgTableApi t, const std::string& keypath_prefix);

    // ---- Worker-6 新增:删除/改描述/全表(设置页必备)----
    // 删除一行
    bool deleteRaw(CfgTableApi t, std::string_view keypath, std::string_view keyname,
                   std::string* err);
    // 更新描述(不改 val)
    bool updateDesc(CfgTableApi t, std::string_view keypath, std::string_view keyname,
                    std::string_view desc, std::string* err);
    // 全表(导出/调试用)
    std::vector<agent::storage::model::entity::ConfigRow> listAll(CfgTableApi t);
};

}  // namespace agent::storage::product::bridge