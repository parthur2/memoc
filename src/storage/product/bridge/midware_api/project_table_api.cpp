// product/bridge/midware_api/project_table_api.cpp —— project.db.project 表桥接
#include "storage/product/bridge/midware_api/project_table_api.h"

#include "storage/product/bridge/facade/storage.h"
#include "storage/product/project/project/project_store.h"

namespace agent::storage::product::bridge {

ProjectTableApi& ProjectTableApi::instance() {
    static ProjectTableApi s;
    return s;
}

bool ProjectTableApi::getProjectTable(long long pid,
                                       agent::storage::model::entity::ProjectTableRow* out,
                                       std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().projectTable(pid).get(pid, out, err);
}

bool ProjectTableApi::setProjectSessionCount(long long pid, long long n, std::string* err) {
    return agent::storage::Storage::instance().projectTable(pid).setSessionCount(pid, n, err);
}

bool ProjectTableApi::touchProject(long long pid, std::string* err) {
    return agent::storage::Storage::instance().projectTable(pid).touch(pid, err);
}

bool ProjectTableApi::updateProjectSchema(long long pid, int schema_version, std::string* err) {
    return agent::storage::Storage::instance().projectTable(pid).updateSchema(pid, schema_version, err);
}

long long ProjectTableApi::initOrTouchProject(long long pid, std::string_view path,
                                                std::string_view display_name, std::string* err) {
    return agent::storage::Storage::instance().projectTable(pid).initOrTouch(pid, path, display_name, err);
}

}  // namespace agent::storage::product::bridge