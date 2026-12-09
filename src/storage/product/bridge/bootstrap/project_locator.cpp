// product/bridge/bootstrap/project_locator.cpp —— cwd → pid 实现
#include "storage/product/bridge/bootstrap/project_locator.h"

#include <string>

#include "storage/model/register/project/project_model.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/project/project_store.h"
#include "support/path_util.h"

namespace agent::storage::product::bridge {

long long Locate(const std::string& abs_cwd,
                const std::string& display_name,
                std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return 0; }
    std::string dn = display_name.empty() ? memoc::util::baseName(abs_cwd) : display_name;
    std::string e;
    long long pid = st.projects().ensureProject(0, abs_cwd, dn, &e);
    if (pid <= 0) { if (err) *err = "ensureProject: " + e; return 0; }
    return pid;
}

}  // namespace agent::storage::product::bridge
