// model/provider/provider_model.cpp —— Provider/Endpoint/Model 三表 model 实现
#include "provider/provider_model.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::ProviderRow;
using entity::EndpointRow;
using entity::ModelRow;

std::vector<ProviderRow> ProviderModel::listProviders() {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "providers";
    cond.fields = "*";
    cond.orders.push_back({"sort_order", true});
    return ProviderRow::fromRawRows(db.query(cond));
}

long long ProviderModel::saveProvider(const ProviderRow& p, std::string* err) {
    auto& db = mgr_.registry();
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "providers";
    ins.columns = {"name", "display_name", "icon", "api_type", "base_url",
                   "api_key", "api_format", "status", "sort_order", "extra",
                   "created_at", "updated_at"};
    ins.rows.push_back({db::Param::t(p.name),
                        db::Param::t(p.display_name),
                        db::Param::t(p.icon),
                        db::Param::t(p.api_type),
                        db::Param::t(p.base_url),
                        db::Param::t(p.api_key),
                        db::Param::t(p.api_format),
                        db::Param::n(p.status),
                        db::Param::n(p.sort_order),
                        db::Param::t(p.extra),
                        db::Param::n(now),
                        db::Param::n(now)});
    return db.insert(ins, err);
}

bool ProviderModel::updateProvider(const ProviderRow& p, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "providers";
    spec.sets.push_back({"display_name", {db::Param::t(p.display_name)}});
    spec.sets.push_back({"icon", {db::Param::t(p.icon)}});
    spec.sets.push_back({"api_type", {db::Param::t(p.api_type)}});
    spec.sets.push_back({"base_url", {db::Param::t(p.base_url)}});
    spec.sets.push_back({"api_key", {db::Param::t(p.api_key)}});
    spec.sets.push_back({"api_format", {db::Param::t(p.api_format)}});
    spec.sets.push_back({"status", {db::Param::n(p.status)}});
    spec.sets.push_back({"sort_order", {db::Param::n(p.sort_order)}});
    spec.sets.push_back({"extra", {db::Param::t(p.extra)}});
    spec.sets.push_back({"updated_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"id", db::WhereItem::Op::Eq, {db::Param::n(p.id)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::deleteProvider(long long id, std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = "providers";
    spec.wheres.push_back({"id", db::WhereItem::Op::Eq, {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

std::vector<EndpointRow> ProviderModel::listEndpoints(long long pid) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "api_endpoints";
    cond.fields = "*";
    if (pid > 0) {
        cond.wheres.push_back({"provider_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    }
    return EndpointRow::fromRawRows(db.query(cond));
}

// 端点 UPSERT：(provider_id, path) 唯一 ⇒ 命中已有行就原地更新（不换 id），否则 INSERT。
// 🔴 之前这里是纯 INSERT：第二次保存同一路径必然撞 UNIQUE(provider_id, path) ⇒
//   「改了端点路径保存不进去」在库层表现为写库失败（前端只看到一句「保存端点失败」）。
long long ProviderModel::saveEndpoint(const EndpointRow& e, std::string* err) {
    long long id = 0;
    for (const auto& r : listEndpoints(e.provider_id)) {
        if (r.path != e.path) continue;
        EndpointRow u = e;
        u.id = r.id;
        if (!updateEndpoint(r.id, u, err)) return 0;
        id = r.id;
        break;
    }
    if (id == 0) id = insertEndpoint(e, err);
    if (id <= 0) return 0;
    // is_default=1 ⇒ 该供应商只留这一条默认端点（其余清 0），默认端点唯一。
    if (e.is_default == 1 && !setDefaultEndpoint(e.provider_id, id, err)) return 0;
    return id;
}

// 端点新行落库（provider_id/path 已确认库里没有）
long long ProviderModel::insertEndpoint(const EndpointRow& e, std::string* err) {
    auto& db = mgr_.registry();
    db::InsertSpec ins;
    ins.table = "api_endpoints";
    ins.columns = {"provider_id", "path", "label", "api_type",
                   "is_default", "status", "sort_order"};
    ins.rows.push_back({db::Param::n(e.provider_id),
                        db::Param::t(e.path),
                        db::Param::t(e.label),
                        db::Param::t(e.api_type),
                        db::Param::n(e.is_default),
                        db::Param::n(e.status),
                        db::Param::n(e.sort_order)});
    return db.insert(ins, err);
}

bool ProviderModel::deleteEndpoint(long long id, std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = "api_endpoints";
    spec.wheres.push_back({"id", db::WhereItem::Op::Eq, {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::updateEndpoint(long long id, const EndpointRow& e, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "api_endpoints";
    spec.sets.push_back({"path",       {db::Param::t(e.path)}});
    spec.sets.push_back({"label",      {db::Param::t(e.label)}});
    spec.sets.push_back({"api_type",   {db::Param::t(e.api_type)}});
    spec.sets.push_back({"is_default", {db::Param::n(e.is_default)}});
    spec.sets.push_back({"status",     {db::Param::n(e.status)}});
    spec.sets.push_back({"sort_order", {db::Param::n(e.sort_order)}});
    spec.wheres.push_back({"id", db::WhereItem::Op::Eq, {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::setDefaultEndpoint(long long provider_id, long long endpoint_id,
                                       std::string* err) {
    auto& db = mgr_.registry();
    // 1. 清掉同 provider 全部 is_default=1
    {
        db::UpdateSpec spec;
        spec.table = "api_endpoints";
        spec.sets.push_back({"is_default", {db::Param::n(0)}});
        spec.wheres.push_back({"provider_id", db::WhereItem::Op::Eq,
                               {db::Param::n(provider_id)}});
        if (db.execute(spec, err) < 0) return false;
    }
    // 2. 把目标 endpoint 标 1
    db::UpdateSpec spec;
    spec.table = "api_endpoints";
    spec.sets.push_back({"is_default", {db::Param::n(1)}});
    spec.wheres.push_back({"id", db::WhereItem::Op::Eq, {db::Param::n(endpoint_id)}});
    spec.wheres.push_back({"provider_id", db::WhereItem::Op::Eq,
                           {db::Param::n(provider_id)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::deleteEndpointsByProvider(long long provider_id, std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = "api_endpoints";
    spec.wheres.push_back({"provider_id", db::WhereItem::Op::Eq,
                           {db::Param::n(provider_id)}});
    return db.execute(spec, err) >= 0;
}

std::vector<ModelRow> ProviderModel::listModels(long long pid) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "models";
    cond.fields = "*";
    if (pid > 0) {
        cond.wheres.push_back({"provider_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    }
    return ModelRow::fromRawRows(db.query(cond));
}

long long ProviderModel::saveModel(const ModelRow& m, std::string* err) {
    auto& db = mgr_.registry();
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "models";
    ins.columns = {"provider_id", "model_id", "display_name", "model_type",
                   "is_default", "status", "context_window", "max_output",
                   "pricing", "extra", "sort_order", "created_at", "updated_at"};
    ins.rows.push_back({db::Param::n(m.provider_id),
                        db::Param::t(m.model_id),
                        db::Param::t(m.display_name),
                        db::Param::t(m.model_type),
                        db::Param::n(m.is_default),
                        db::Param::n(m.status),
                        db::Param::n(m.context_window),
                        db::Param::n(m.max_output),
                        db::Param::t(m.pricing),
                        db::Param::t(m.extra),
                        db::Param::n(m.sort_order),
                        db::Param::n(now),
                        db::Param::n(now)});
    return db.insert(ins, err);
}

bool ProviderModel::deleteModel(long long mid, std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = "models";
    spec.wheres.push_back({"mid", db::WhereItem::Op::Eq, {db::Param::n(mid)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::updateModel(long long mid, const ModelRow& m, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "models";
    spec.sets.push_back({"model_id",       {db::Param::t(m.model_id)}});
    spec.sets.push_back({"display_name",   {db::Param::t(m.display_name)}});
    spec.sets.push_back({"model_type",     {db::Param::t(m.model_type)}});
    spec.sets.push_back({"context_window", {db::Param::n(m.context_window)}});
    spec.sets.push_back({"max_output",     {db::Param::n(m.max_output)}});
    spec.sets.push_back({"pricing",        {db::Param::t(m.pricing)}});
    spec.sets.push_back({"extra",          {db::Param::t(m.extra)}});
    spec.sets.push_back({"sort_order",     {db::Param::n(m.sort_order)}});
    spec.sets.push_back({"status",         {db::Param::n(m.status)}});
    spec.sets.push_back({"updated_at",     {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"mid", db::WhereItem::Op::Eq, {db::Param::n(mid)}});
    return db.execute(spec, err) > 0;
}

bool ProviderModel::setDefaultModel(long long mid, std::string* err) {
    auto& db = mgr_.registry();
    // 1. 清全库 is_default=1（唯一索引 ux_models_default 排斥重复）
    {
        db::UpdateSpec spec;
        spec.table = "models";
        spec.sets.push_back({"is_default", {db::Param::n(0)}});
        spec.wheres.push_back({"is_default", db::WhereItem::Op::Eq, {db::Param::n(1)}});
        if (db.execute(spec, err) < 0) return false;
    }
    // 2. 把目标 model 标 1
    db::UpdateSpec spec;
    spec.table = "models";
    spec.sets.push_back({"is_default", {db::Param::n(1)}});
    spec.sets.push_back({"updated_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"mid", db::WhereItem::Op::Eq, {db::Param::n(mid)}});
    return db.execute(spec, err) > 0;
}

ModelRow ProviderModel::getDefaultModel(std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "models";
    cond.fields = "*";
    cond.wheres.push_back({"is_default", db::WhereItem::Op::Eq, {db::Param::n(1)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    ModelRow out;
    if (!rows.empty()) out = ModelRow::fromRawRow(rows[0]);
    return out;
}

std::vector<ModelRow> ProviderModel::listAllAcrossProviders(std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "models";
    cond.fields = "*";
    cond.orders.push_back({"provider_id", true});
    cond.orders.push_back({"sort_order", true});
    cond.orders.push_back({"mid", true});
    return ModelRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model