// product/config/config_store.cpp —— 配置业务流程实现
#include "config/config_store.h"

namespace agent::storage::product {

bool ConfigStore::ensureSchema(std::string* err) {
    return model_.ensureSchema(err);
}
bool ConfigStore::getRaw(model::entity::CfgTable t, std::string_view keypath,
                          std::string_view keyname, std::string* out) {
    return model_.getRaw(t, keypath, keyname, out);
}
bool ConfigStore::setRaw(model::entity::CfgTable t, std::string_view keypath,
                          std::string_view keyname, std::string_view val,
                          std::string_view desc, std::string* err) {
    return model_.setRaw(t, keypath, keyname, val, desc, err);
}
std::vector<model::entity::ConfigRow> ConfigStore::listPrefix(model::entity::CfgTable t,
                                                                 std::string_view keypath_prefix) {
    return model_.listPrefix(t, keypath_prefix);
}

bool ConfigStore::deleteRaw(model::entity::CfgTable t, std::string_view keypath,
                            std::string_view keyname, std::string* err) {
    return model_.deleteRaw(t, keypath, keyname, err);
}

bool ConfigStore::updateDesc(model::entity::CfgTable t, std::string_view keypath,
                             std::string_view keyname, std::string_view desc,
                             std::string* err) {
    return model_.updateDesc(t, keypath, keyname, desc, err);
}

std::vector<model::entity::ConfigRow> ConfigStore::listAll(model::entity::CfgTable t) {
    return model_.listAll(t);
}
int ConfigStore::getInt(model::entity::CfgTable t, const char* keypath, const char* keyname,
                        int def, model::entity::CfgDiag* diag, const char* label) {
    return model_.getInt(t, keypath, keyname, def, diag, label);
}
bool ConfigStore::getBool(model::entity::CfgTable t, const char* keypath, const char* keyname,
                          bool def, model::entity::CfgDiag* diag, const char* label) {
    return model_.getBool(t, keypath, keyname, def, diag, label);
}
std::string ConfigStore::getStr(model::entity::CfgTable t, const char* keypath,
                                 const char* keyname, std::string_view def,
                                 model::entity::CfgDiag* diag, const char* label) {
    return model_.getStr(t, keypath, keyname, def, diag, label);
}

}  // namespace agent::storage::product