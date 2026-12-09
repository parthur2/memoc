// product/provider/provider_store.cpp —— Provider 业务流程实现
#include "provider/provider_store.h"

namespace agent::storage::product {

std::vector<model::entity::ProviderRow> ProviderStore::listProviders() {
    return model_.listProviders();
}
long long ProviderStore::saveProvider(const model::entity::ProviderRow& row, std::string* err) {
    return model_.saveProvider(row, err);
}
bool ProviderStore::updateProvider(const model::entity::ProviderRow& row, std::string* err) {
    return model_.updateProvider(row, err);
}
bool ProviderStore::deleteProvider(long long id, std::string* err) {
    return model_.deleteProvider(id, err);
}

std::vector<model::entity::EndpointRow> ProviderStore::listEndpoints(long long provider_id) {
    return model_.listEndpoints(provider_id);
}
long long ProviderStore::saveEndpoint(const model::entity::EndpointRow& row, std::string* err) {
    return model_.saveEndpoint(row, err);
}
bool ProviderStore::updateEndpoint(long long id, const model::entity::EndpointRow& row,
                                   std::string* err) {
    return model_.updateEndpoint(id, row, err);
}
bool ProviderStore::setDefaultEndpoint(long long provider_id, long long endpoint_id,
                                       std::string* err) {
    return model_.setDefaultEndpoint(provider_id, endpoint_id, err);
}
bool ProviderStore::deleteEndpoint(long long id, std::string* err) {
    return model_.deleteEndpoint(id, err);
}
bool ProviderStore::deleteAllByProvider(long long provider_id, std::string* err) {
    return model_.deleteEndpointsByProvider(provider_id, err);
}

std::vector<model::entity::ModelRow> ProviderStore::listModels(long long provider_id) {
    return model_.listModels(provider_id);
}
long long ProviderStore::saveModel(const model::entity::ModelRow& row, std::string* err) {
    return model_.saveModel(row, err);
}
bool ProviderStore::updateModel(long long mid, const model::entity::ModelRow& row,
                                std::string* err) {
    return model_.updateModel(mid, row, err);
}
bool ProviderStore::setDefaultModel(long long mid, std::string* err) {
    return model_.setDefaultModel(mid, err);
}
bool ProviderStore::deleteModel(long long mid, std::string* err) {
    return model_.deleteModel(mid, err);
}
model::entity::ModelRow ProviderStore::getDefaultModel(std::string* err) {
    return model_.getDefaultModel(err);
}
std::vector<model::entity::ModelRow> ProviderStore::listAllAcrossProviders(std::string* err) {
    return model_.listAllAcrossProviders(err);
}

}  // namespace agent::storage::product