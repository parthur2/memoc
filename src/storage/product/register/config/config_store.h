// product/config/config_store.h —— 配置（base_config / agent_config）业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/config.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/register/config/config_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ConfigStore {
public:
    friend class ::agent::storage::Storage;
    explicit ConfigStore(model::ConfigModel& m) : model_(m) {}

    bool ensureSchema(std::string* err);
    bool getRaw(model::entity::CfgTable t, std::string_view keypath,
                std::string_view keyname, std::string* out);
    bool setRaw(model::entity::CfgTable t, std::string_view keypath,
                std::string_view keyname, std::string_view val, std::string_view desc,
                std::string* err);
    std::vector<model::entity::ConfigRow> listPrefix(model::entity::CfgTable t,
                                                       std::string_view keypath_prefix);
    bool deleteRaw(model::entity::CfgTable t, std::string_view keypath,
                   std::string_view keyname, std::string* err);
    bool updateDesc(model::entity::CfgTable t, std::string_view keypath,
                    std::string_view keyname, std::string_view desc, std::string* err);
    std::vector<model::entity::ConfigRow> listAll(model::entity::CfgTable t);

    int getInt(model::entity::CfgTable t, const char* keypath, const char* keyname,
               int def, model::entity::CfgDiag* diag, const char* label);
    bool getBool(model::entity::CfgTable t, const char* keypath, const char* keyname,
                 bool def, model::entity::CfgDiag* diag, const char* label);
    std::string getStr(model::entity::CfgTable t, const char* keypath, const char* keyname,
                        std::string_view def, model::entity::CfgDiag* diag,
                        const char* label);

private:
    model::ConfigModel& model_;
    model::ConfigModel& configModel_() {
        return model::ModelManager::instance().configs();
    }
};

}  // namespace agent::storage::product