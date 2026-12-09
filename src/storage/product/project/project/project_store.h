// product/project/project/project_store.h —— project.db.project 表业务流程封装
// 项目级元数据。注意命名:不要与 register/project/project_store(管 registry.db.projectlist 表)混淆。
#pragma once

#include <string>

#include "storage/model/entity/project_table.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/project/project/project_table_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ProjectTableStore {
public:
    friend class ::agent::storage::Storage;
    explicit ProjectTableStore(model::ProjectTableModel& m) : model_(m) {}

    // 已存在则 touch path/display_name;否则 insert。
    long long initOrTouch(long long pid, std::string_view path,
                          std::string_view display_name, std::string* err);
    bool get(long long pid, model::entity::ProjectTableRow* out, std::string* err);
    bool setSessionCount(long long pid, long long n, std::string* err);
    bool touch(long long pid, std::string* err);
    bool updateSchema(long long pid, int schema_version, std::string* err);

private:
    model::ProjectTableModel& model_;
    model::ProjectTableModel& projectTableModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().project_table();
    }
};

}  // namespace agent::storage::product
