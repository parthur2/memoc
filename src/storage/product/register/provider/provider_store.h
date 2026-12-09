// product/provider/provider_store.h —— Provider/Endpoint/Model 业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/provider.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/register/provider/provider_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ProviderStore {
public:
    friend class ::agent::storage::Storage;
    explicit ProviderStore(model::ProviderModel& m) : model_(m) {}

    std::vector<model::entity::ProviderRow> listProviders();
    long long saveProvider(const model::entity::ProviderRow& row, std::string* err);
    bool updateProvider(const model::entity::ProviderRow& row, std::string* err);
    bool deleteProvider(long long id, std::string* err);

    std::vector<model::entity::EndpointRow> listEndpoints(long long provider_id);
    long long saveEndpoint(const model::entity::EndpointRow& row, std::string* err);
    bool updateEndpoint(long long id, const model::entity::EndpointRow& row, std::string* err);
    bool setDefaultEndpoint(long long provider_id, long long endpoint_id, std::string* err);
    bool deleteEndpoint(long long id, std::string* err);
    bool deleteAllByProvider(long long provider_id, std::string* err);

    std::vector<model::entity::ModelRow> listModels(long long provider_id);
    long long saveModel(const model::entity::ModelRow& row, std::string* err);
    bool updateModel(long long mid, const model::entity::ModelRow& row, std::string* err);
    bool setDefaultModel(long long mid, std::string* err);
    bool deleteModel(long long mid, std::string* err);
    model::entity::ModelRow getDefaultModel(std::string* err);
    std::vector<model::entity::ModelRow> listAllAcrossProviders(std::string* err);

private:
    model::ProviderModel& model_;
    model::ProviderModel& providerModel_() {
        return model::ModelManager::instance().providers();
    }
};

}  // namespace agent::storage::product