// model/provider/provider_model.h —— Provider/Endpoint/Model 三表 model
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/provider.h"

namespace agent::storage::model {

class ProviderModel {
private:
    friend class RegisterModels;
    explicit ProviderModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    std::vector<entity::ProviderRow> listProviders();
    long long saveProvider(const entity::ProviderRow& row, std::string* err);
    bool updateProvider(const entity::ProviderRow& row, std::string* err);
    bool deleteProvider(long long id, std::string* err);

    std::vector<entity::EndpointRow> listEndpoints(long long provider_id);
    // 端点 UPSERT：(provider_id, path) 命中已有行则原地更新、不换 id；
    // is_default=1 时把同供应商其它端点的 is_default 清 0（默认端点唯一）。
    long long saveEndpoint(const entity::EndpointRow& row, std::string* err);
    bool updateEndpoint(long long id, const entity::EndpointRow& row, std::string* err);
    bool setDefaultEndpoint(long long provider_id, long long endpoint_id, std::string* err);
    bool deleteEndpoint(long long id, std::string* err);
    bool deleteEndpointsByProvider(long long provider_id, std::string* err);

    std::vector<entity::ModelRow> listModels(long long provider_id);
    long long saveModel(const entity::ModelRow& row, std::string* err);
    // mid = 模型行主键（models.mid）
    bool updateModel(long long mid, const entity::ModelRow& row, std::string* err);
    bool setDefaultModel(long long mid, std::string* err);
    bool deleteModel(long long mid, std::string* err);
    entity::ModelRow getDefaultModel(std::string* err);
    std::vector<entity::ModelRow> listAllAcrossProviders(std::string* err);

private:
    // 端点新行落库（saveEndpoint 内部用：provider_id/path 库里没有时）
    long long insertEndpoint(const entity::EndpointRow& row, std::string* err);
    db::DbManager& mgr_;
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model