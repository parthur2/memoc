// product/register/meta/meta_store.cpp —— MetaStore 实现
#include "meta/meta_store.h"

namespace agent::storage::product {

bool MetaStore::get(std::string_view key, std::string* out, std::string* err) {
    return model_.get(key, out, err);
}

bool MetaStore::set(std::string_view key, std::string_view value, std::string* err) {
    return model_.set(key, value, err);
}

std::vector<std::pair<std::string, std::string>> MetaStore::all() {
    return model_.all();
}

}  // namespace agent::storage::product
