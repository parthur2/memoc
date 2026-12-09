// model/entity/provider.cpp —— ProviderRow / EndpointRow / ModelRow 转换
#include "storage/model/entity/provider.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ProviderRow ProviderRow::fromRawRow(const db::RawRow& r) {
    ProviderRow p;
    p.id           = std::atoll(r.get("id").c_str());
    p.name         = r.get("name");
    p.display_name = r.get("display_name");
    p.icon         = r.get("icon");
    p.api_type     = r.get("api_type");
    p.base_url     = r.get("base_url");
    p.api_key      = r.get("api_key");
    p.api_format   = r.get("api_format");
    p.status       = std::atoi(r.get("status").c_str());
    p.sort_order   = std::atoi(r.get("sort_order").c_str());
    p.extra        = r.get("extra");
    p.created_at   = std::atoll(r.get("created_at").c_str());
    p.updated_at   = std::atoll(r.get("updated_at").c_str());
    return p;
}

std::vector<ProviderRow> ProviderRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ProviderRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

EndpointRow EndpointRow::fromRawRow(const db::RawRow& r) {
    EndpointRow e;
    e.id          = std::atoll(r.get("id").c_str());
    e.provider_id = std::atoll(r.get("provider_id").c_str());
    e.path        = r.get("path");
    e.label       = r.get("label");
    e.api_type    = r.get("api_type");
    e.is_default  = std::atoi(r.get("is_default").c_str());
    e.status      = std::atoi(r.get("status").c_str());
    e.sort_order  = std::atoi(r.get("sort_order").c_str());
    return e;
}

std::vector<EndpointRow> EndpointRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<EndpointRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

ModelRow ModelRow::fromRawRow(const db::RawRow& r) {
    ModelRow m;
    m.mid            = std::atoll(r.get("mid").c_str());
    m.provider_id    = std::atoll(r.get("provider_id").c_str());
    m.model_id       = r.get("model_id");
    m.display_name   = r.get("display_name");
    m.model_type     = r.get("model_type");
    m.is_default     = std::atoi(r.get("is_default").c_str());
    m.status         = std::atoi(r.get("status").c_str());
    m.context_window = std::atoll(r.get("context_window").c_str());
    m.max_output     = std::atoll(r.get("max_output").c_str());
    m.pricing        = r.get("pricing");
    m.extra          = r.get("extra");
    m.sort_order     = std::atoi(r.get("sort_order").c_str());
    m.created_at     = std::atoll(r.get("created_at").c_str());
    m.updated_at     = std::atoll(r.get("updated_at").c_str());
    return m;
}

std::vector<ModelRow> ModelRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ModelRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity