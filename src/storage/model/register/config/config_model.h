// model/config/config_model.h —— ConfigModel（针对 base_config / agent_config 两表）
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/config.h"

namespace agent::storage::model {

class ConfigModel {
private:
    friend class RegisterModels;
    explicit ConfigModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    bool ensureSchema(std::string* err);
    bool getRaw(entity::CfgTable t, std::string_view keypath, std::string_view keyname,
                std::string* out);
    bool setRaw(entity::CfgTable t, std::string_view keypath, std::string_view keyname,
                std::string_view val, std::string_view desc, std::string* err);
    std::vector<entity::ConfigRow> listPrefix(entity::CfgTable t,
                                                std::string_view keypath_prefix);
    bool deleteRaw(entity::CfgTable t, std::string_view keypath, std::string_view keyname,
                   std::string* err);
    bool updateDesc(entity::CfgTable t, std::string_view keypath, std::string_view keyname,
                    std::string_view desc, std::string* err);
    std::vector<entity::ConfigRow> listAll(entity::CfgTable t);

    int getInt(entity::CfgTable t, const char* keypath, const char* keyname,
               int def, entity::CfgDiag* diag, const char* label);
    bool getBool(entity::CfgTable t, const char* keypath, const char* keyname,
                 bool def, entity::CfgDiag* diag, const char* label);
    std::string getStr(entity::CfgTable t, const char* keypath, const char* keyname,
                       std::string_view def, entity::CfgDiag* diag, const char* label);

private:
    db::DbManager& mgr_;
    const char* tableName_(entity::CfgTable t) const;
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model