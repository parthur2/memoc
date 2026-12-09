// product/project/project/project_store.cpp —— ProjectTableStore 实现
#include "project/project_store.h"

namespace agent::storage::product {

long long ProjectTableStore::initOrTouch(long long pid, std::string_view path,
                                         std::string_view display_name,
                                         std::string* err) {
    return model_.initOrTouch(pid, path, display_name, err);
}

bool ProjectTableStore::get(long long pid, model::entity::ProjectTableRow* out,
                            std::string* err) {
    return model_.get(pid, out, err);
}

bool ProjectTableStore::setSessionCount(long long pid, long long n, std::string* err) {
    return model_.setSessionCount(pid, n, err);
}

bool ProjectTableStore::touch(long long pid, std::string* err) {
    return model_.touch(pid, err);
}

bool ProjectTableStore::updateSchema(long long pid, int schema_version, std::string* err) {
    return model_.updateSchema(pid, schema_version, err);
}

}  // namespace agent::storage::product
