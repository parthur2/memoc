// product/bridge/midware_api/config_crud_api.cpp —— 走 ConfigStore 转发
#include "storage/product/bridge/midware_api/config_crud_api.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/config/config_store.h"

namespace agent::storage::product::bridge {

namespace {

agent::storage::model::entity::CfgTable toModel(CfgTableApi t) {
    return (t == CfgTableApi::Agent)
               ? agent::storage::model::entity::CfgTable::Agent
               : agent::storage::model::entity::CfgTable::Base;
}

}  // namespace

ConfigCrudApi& ConfigCrudApi::instance() {
    static ConfigCrudApi s;
    return s;
}

bool ConfigCrudApi::ensureSchema(std::string* err) {
    return agent::storage::Storage::instance().configs().ensureSchema(err);
}

std::string ConfigCrudApi::getStr(CfgTableApi t, const std::string& keypath, const std::string& keyname,
                                  const std::string& def) {
    return agent::storage::Storage::instance().configs().getStr(
        toModel(t), keypath.c_str(), keyname.c_str(), def, nullptr, nullptr);
}
int ConfigCrudApi::getInt(CfgTableApi t, const std::string& keypath, const std::string& keyname, int def) {
    return agent::storage::Storage::instance().configs().getInt(
        toModel(t), keypath.c_str(), keyname.c_str(), def, nullptr, nullptr);
}
bool ConfigCrudApi::getBool(CfgTableApi t, const std::string& keypath, const std::string& keyname, bool def) {
    return agent::storage::Storage::instance().configs().getBool(
        toModel(t), keypath.c_str(), keyname.c_str(), def, nullptr, nullptr);
}

bool ConfigCrudApi::setRaw(CfgTableApi t, const std::string& keypath, const std::string& keyname,
                           const std::string& val, const std::string& desc, std::string* err) {
    return agent::storage::Storage::instance().configs().setRaw(
        toModel(t), keypath, keyname, val, desc, err);
}

std::vector<std::string> ConfigCrudApi::listPrefix(CfgTableApi t, const std::string& keypath_prefix) {
    auto rows = agent::storage::Storage::instance().configs().listPrefix(toModel(t), keypath_prefix);
    std::vector<std::string> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        out.push_back(r.fullKey());
    }
    return out;
}

// ---- Worker-6 新增 ----

bool ConfigCrudApi::deleteRaw(CfgTableApi t, std::string_view keypath, std::string_view keyname,
                              std::string* err) {
    return agent::storage::Storage::instance().configs().deleteRaw(toModel(t), keypath, keyname, err);
}

bool ConfigCrudApi::updateDesc(CfgTableApi t, std::string_view keypath, std::string_view keyname,
                               std::string_view desc, std::string* err) {
    return agent::storage::Storage::instance().configs().updateDesc(toModel(t), keypath, keyname, desc, err);
}

std::vector<agent::storage::model::entity::ConfigRow>
ConfigCrudApi::listAll(CfgTableApi t) {
    return agent::storage::Storage::instance().configs().listAll(toModel(t));
}

}  // namespace agent::storage::product::bridge