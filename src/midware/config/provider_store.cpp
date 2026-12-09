// midware/provider_store.cpp —— 模型供应商 / 模型库 → 共用 SQLite（见 provider_store.h 纪律块）
// 改写(Phase 12):直走 midware::Store(new storage facade)。
//   toProvider/toEndpoint/toModel 三个 helper 不再需要:midware::Store::listProviders()
//   返回的 midware::ProviderRow 与本文件的 provider_store::ProviderRow 字段同形,直接
//   字段拷贝即可。providerById/endpointById/modelById 三个 helper 也不需要:Store
//   已暴露同名方法。
//   agent::db::registry() 替换为 midware::Store::instance().db().registry()。
#include "provider_store.h"

#include "registry_store.h"  // ensureOpen（复用同一个幂等 open）

#include "../_util/midware_storage.h"
#include "support/json_mini.h"
#include "support/model_extra.h"

#include <string>
#include <vector>

namespace midware::provider_store {

namespace {

// 🔴 models.extra 的解析口径统一在 utils/support/model_extra.h
//    （原来这里与 midware_storage_settings.cpp 各写了一份 temperature 的解析）。
using agent::model_extra::chatTemplateKwargs;
using agent::model_extra::temperature;

}  // namespace

bool ensureOpen(std::string* err) {
    return midware::registry_store::ensureOpen(err);
}

std::vector<ProviderRow> listProviders() {
    std::vector<ProviderRow> out;
    for (const auto& r : midware::Store::instance().listProviders()) {
        ProviderRow p;
        p.id = r.id; p.name = r.name; p.display_name = r.display_name; p.icon = r.icon;
        p.api_type = r.api_type; p.base_url = r.base_url; p.api_key = r.api_key; p.api_format = r.api_format;
        p.status = r.status; p.sort_order = r.sort_order; p.extra = r.extra;
        p.created_at = r.created_at; p.updated_at = r.updated_at;
        out.push_back(std::move(p));
    }
    return out;
}

OpStatus saveProvider(const NewProvider& p, ProviderRow* out, std::string* err) {
    if (err) err->clear();
    if (p.name.empty()) { if (err) *err = "saveProvider: name 不能为空"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    if (st.providerNameOwner(p.name) > 0) {
        if (err) *err = "供应商标识已被占用: " + p.name; return OpStatus::NameTaken;
    }
    midware::ProviderRow r;
    r.name = p.name;
    r.display_name = p.display_name.empty() ? p.name : p.display_name;
    r.icon = p.icon;
    r.api_type = p.api_type; r.base_url = p.base_url; r.api_key = p.api_key; r.api_format = p.api_format;
    r.sort_order = p.sort_order; r.extra = p.extra;
    const long long id = st.saveProvider(&r, err);
    if (id <= 0) return err && err->find("providers.name") != std::string::npos
                        ? OpStatus::NameTaken : OpStatus::Error;
    if (!st.providerById(id, &r)) { if (err) *err = "saveProvider: 创建后回读不到供应商行"; return OpStatus::Error; }
    if (out) {
        ProviderRow op;
        op.id = r.id; op.name = r.name; op.display_name = r.display_name; op.icon = r.icon;
        op.api_type = r.api_type; op.base_url = r.base_url; op.api_key = r.api_key; op.api_format = r.api_format;
        op.status = r.status; op.sort_order = r.sort_order; op.extra = r.extra;
        op.created_at = r.created_at; op.updated_at = r.updated_at;
        *out = std::move(op);
    }
    return OpStatus::Ok;
}

OpStatus updateProvider(long long id, const NewProvider& p, ProviderRow* out, std::string* err) {
    if (err) err->clear();
    if (id <= 0 || p.name.empty()) { if (err) *err = "updateProvider: id/name 无效"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    midware::ProviderRow r;
    if (!st.providerById(id, &r)) { if (err) *err = "供应商不存在: " + std::to_string(id); return OpStatus::NotFound; }
    const long long owner = st.providerNameOwner(p.name);
    if (owner > 0 && owner != id) { if (err) *err = "供应商标识已被占用: " + p.name; return OpStatus::NameTaken; }
    r.name = p.name;
    r.display_name = p.display_name.empty() ? p.name : p.display_name;
    r.icon = p.icon;
    r.api_type = p.api_type; r.base_url = p.base_url; r.api_key = p.api_key; r.api_format = p.api_format;
    r.sort_order = p.sort_order; r.extra = p.extra;
    if (!st.updateProvider(&r, err)) return OpStatus::Error;
    if (!st.providerById(id, &r)) { if (err) *err = "updateProvider: 更新后回读不到供应商行"; return OpStatus::Error; }
    if (out) {
        ProviderRow op;
        op.id = r.id; op.name = r.name; op.display_name = r.display_name; op.icon = r.icon;
        op.api_type = r.api_type; op.base_url = r.base_url; op.api_key = r.api_key; op.api_format = r.api_format;
        op.status = r.status; op.sort_order = r.sort_order; op.extra = r.extra;
        op.created_at = r.created_at; op.updated_at = r.updated_at;
        *out = std::move(op);
    }
    return OpStatus::Ok;
}

OpStatus deleteProvider(long long id, std::string* err) {
    if (err) err->clear();
    if (id <= 0) { if (err) *err = "deleteProvider: id 无效"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    midware::ProviderRow r;
    if (!st.providerById(id, &r)) { if (err) *err = "供应商不存在: " + std::to_string(id); return OpStatus::NotFound; }
    if (!st.deleteProvider(id, err)) return OpStatus::Error;
    return OpStatus::Ok;
}

std::vector<EndpointRow> listEndpoints(long long provider_id) {
    std::vector<EndpointRow> out;
    for (const auto& r : midware::Store::instance().listEndpoints(provider_id)) {
        EndpointRow e;
        e.id = r.id; e.provider_id = r.provider_id; e.path = r.path; e.label = r.label;
        e.api_type = r.api_type; e.is_default = r.is_default; e.status = r.status;
        e.sort_order = r.sort_order;
        out.push_back(std::move(e));
    }
    return out;
}

OpStatus saveEndpoint(const NewEndpoint& e, EndpointRow* out, std::string* err) {
    if (err) err->clear();
    if (e.provider_id <= 0 || e.path.empty()) {
        if (err) *err = "saveEndpoint: provider_id/path 无效"; return OpStatus::Invalid;
    }
    auto& st = midware::Store::instance();
    midware::ProviderRow pr;
    if (!st.providerById(e.provider_id, &pr)) {
        if (err) *err = "供应商不存在: " + std::to_string(e.provider_id); return OpStatus::NotFound;
    }
    midware::EndpointRow r;
    r.provider_id = e.provider_id; r.path = e.path; r.label = e.label; r.api_type = e.api_type;
    r.is_default = e.is_default; r.sort_order = e.sort_order;
    const long long id = st.saveEndpoint(&r, err);
    if (id <= 0) return OpStatus::Error;
    if (!st.endpointById(id, &r)) { if (err) *err = "saveEndpoint: 保存后回读不到端点行"; return OpStatus::Error; }
    if (out) {
        EndpointRow oe;
        oe.id = r.id; oe.provider_id = r.provider_id; oe.path = r.path; oe.label = r.label;
        oe.api_type = r.api_type; oe.is_default = r.is_default; oe.status = r.status;
        oe.sort_order = r.sort_order;
        *out = std::move(oe);
    }
    return OpStatus::Ok;
}

OpStatus deleteEndpoint(long long id, std::string* err) {
    if (err) err->clear();
    if (id <= 0) { if (err) *err = "deleteEndpoint: id 无效"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    midware::EndpointRow r;
    if (!st.endpointById(id, &r)) { if (err) *err = "端点不存在: " + std::to_string(id); return OpStatus::NotFound; }
    if (!st.deleteEndpoint(id, err)) return OpStatus::Error;
    return OpStatus::Ok;
}

std::vector<ModelRow> listModels(long long provider_id) {
    std::vector<ModelRow> out;
    for (const auto& r : midware::Store::instance().listModels(provider_id)) {
        ModelRow m;
        m.mid = r.mid; m.provider_id = r.provider_id; m.model_id = r.model_id; m.display_name = r.display_name;
        m.model_type = r.model_type; m.is_default = r.is_default; m.status = r.status;
        m.context_window = r.context_window; m.max_output = r.max_output;
        m.pricing = r.pricing; m.extra = r.extra; m.sort_order = r.sort_order;
        m.created_at = r.created_at; m.updated_at = r.updated_at;
        out.push_back(std::move(m));
    }
    return out;
}

// 找 (provider_id, model_id) 已存在的模型行；found=false ⇒ 新行（走 INSERT）。
static bool findModelRow(midware::Store& st, long long pid,
                         const std::string& modelId, midware::ModelRow& out) {
    for (const auto& x : st.listModels(pid)) {
        if (x.model_id == modelId) { out = x; return true; }
    }
    return false;
}

// 把 NewModel 铺到一行上（保留原行的 mid / created_at）。
static void fillModelRow(midware::ModelRow& r, const NewModel& m, long long now) {
    r.provider_id = m.provider_id; r.model_id = m.model_id; r.display_name = m.display_name;
    r.model_type = m.model_type; r.is_default = m.is_default;
    r.context_window = m.context_window; r.max_output = m.max_output;
    r.pricing = m.pricing; r.extra = m.extra; r.sort_order = m.sort_order;
    if (r.created_at == 0) r.created_at = now;
    r.updated_at = now;
}

OpStatus saveModel(const NewModel& m, ModelRow* out, std::string* err) {
    if (err) err->clear();
    if (m.provider_id <= 0 || m.model_id.empty()) {
        if (err) *err = "saveModel: provider_id/model_id 无效"; return OpStatus::Invalid;
    }
    auto& st = midware::Store::instance();
    midware::ProviderRow pr;
    if (!st.providerById(m.provider_id, &pr)) {
        if (err) *err = "供应商不存在: " + std::to_string(m.provider_id); return OpStatus::NotFound;
    }
    midware::ModelRow r;
    const bool exists = findModelRow(st, m.provider_id, m.model_id, r);
    fillModelRow(r, m, midware::nowMs());
    long long mid = 0;
    if (exists) {
        // 🔴 已有行必须走 UPDATE：INSERT 会撞 UNIQUE(provider_id, model_id) ⇒ 编辑保存必失败。
        // is_default 全库唯一（ux_models_default）：先把全库其它行清 0，再让本行置 1。
        if (m.is_default == 1 && !st.setModelDefault(r.mid, err)) {
            if (err && err->empty()) *err = "saveModel: 设置默认模型失败";
            return OpStatus::Error;
        }
        if (!st.updateModel(&r, err)) {
            if (err && err->empty()) *err = "saveModel: 更新模型行失败";
            return OpStatus::Error;
        }
        mid = r.mid;
    } else {
        mid = st.saveModel(&r, err);
        if (mid <= 0) return OpStatus::Error;
        if (m.is_default == 1 && !st.setModelDefault(mid, err)) {
            if (err && err->empty()) *err = "saveModel: 设置默认模型失败";
            return OpStatus::Error;
        }
    }
    if (!st.modelById(mid, &r)) { if (err) *err = "saveModel: 保存后回读不到模型行"; return OpStatus::Error; }
    if (out) {
        ModelRow om;
        om.mid = r.mid; om.provider_id = r.provider_id; om.model_id = r.model_id; om.display_name = r.display_name;
        om.model_type = r.model_type; om.is_default = r.is_default; om.status = r.status;
        om.context_window = r.context_window; om.max_output = r.max_output;
        om.pricing = r.pricing; om.extra = r.extra; om.sort_order = r.sort_order;
        om.created_at = r.created_at; om.updated_at = r.updated_at;
        *out = std::move(om);
    }
    return OpStatus::Ok;
}

OpStatus deleteModel(long long mid, std::string* err) {
    if (err) err->clear();
    if (mid <= 0) { if (err) *err = "deleteModel: mid 无效"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    midware::ModelRow r;
    if (!st.modelById(mid, &r)) { if (err) *err = "模型不存在: " + std::to_string(mid); return OpStatus::NotFound; }
    if (!st.deleteModel(mid, err)) return OpStatus::Error;
    return OpStatus::Ok;
}

int deleteModelsByIds(const std::vector<long long>& mids, std::string* err) {
    if (err) err->clear();
    if (mids.empty()) return 0;
    for (long long mid : mids) if (mid <= 0) { if (err) *err = "deleteModelsByIds: mid 无效"; return -1; }
    auto& st = midware::Store::instance();
    int changed = 0;
    for (long long mid : mids) {
        if (st.deleteModel(mid, nullptr)) ++changed;
    }
    return changed;
}

// 把「模型行 + 供应商行」铺成可直接灌 LLMLoopConfig 的参数（两个 resolve 入口共用）。
static void fillChatModelParams(const midware::ModelRow& m, const midware::ProviderRow& p,
                                ChatModelParams* out) {
    if (!out) return;
    out->model_id = m.model_id;
    out->base_url = p.base_url;
    // 默认端点路径（供应商设置页选的「端点路径」）：空 = 没配 ⇒ 调用方回退 /chat/completions。
    out->endpoint_path = midware::defaultChatEndpointPath(m.provider_id, p.base_url);
    out->api_key = p.api_key;
    out->api_type = p.api_type.empty() ? std::string("openai") : p.api_type;
    out->support_vision = (m.model_type == "multimodal") ? 1 : 0;
    out->context_window = m.context_window;
    out->max_output     = m.max_output;
    // 采样温度：模型级参数存 models.extra 的 JSON（不新增列）⇒ 0 = 没配 = 用默认。
    out->temperature    = temperature(m.extra);
    // jinja 模板变量：同样存 models.extra（不新增列）⇒ 空 = 没配 = 不下发。
    out->chat_template_kwargs = chatTemplateKwargs(m.extra);
}

OpStatus resolveChatModel(const std::string& model_id, ChatModelParams* out, std::string* err) {
    if (err) err->clear();
    if (model_id.empty()) { if (err) *err = "resolveChatModel: model_id 为空"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    // 跨 provider 找
    bool found = false;
    midware::ModelRow best;
    for (const auto& p : st.listProviders()) {
        for (const auto& m : st.listModels(p.id)) {
            if (m.model_id != model_id) continue;
            if (m.status == 0) continue;
            if (!found) { best = m; found = true; continue; }
            const bool better = (m.is_default != best.is_default) ? (m.is_default > best.is_default)
                                : (m.sort_order != best.sort_order) ? (m.sort_order < best.sort_order)
                                : (m.mid < best.mid);
            if (better) best = m;
        }
    }
    if (!found) { if (err) *err = "模型不在模型库中（或已停用）: " + model_id; return OpStatus::NotFound; }
    midware::ProviderRow p;
    if (!st.providerById(best.provider_id, &p)) {
        if (err) *err = "模型的供应商不存在: " + std::to_string(best.provider_id);
        return OpStatus::NotFound;
    }
    fillChatModelParams(best, p, out);
    return OpStatus::Ok;
}

OpStatus resolveChatModelByMid(long long mid, ChatModelParams* out, std::string* err) {
    if (err) err->clear();
    if (mid <= 0) { if (err) *err = "resolveChatModelByMid: mid 无效"; return OpStatus::Invalid; }
    auto& st = midware::Store::instance();
    midware::ModelRow m;
    if (!st.modelById(mid, &m)) {
        if (err) *err = "模型不存在: " + std::to_string(mid);
        return OpStatus::NotFound;
    }
    if (m.status == 0) {
        if (err) *err = "模型已停用: " + m.model_id;
        return OpStatus::NotFound;
    }
    midware::ProviderRow p;
    if (!st.providerById(m.provider_id, &p)) {
        if (err) *err = "模型的供应商不存在: " + std::to_string(m.provider_id);
        return OpStatus::NotFound;
    }
    fillChatModelParams(m, p, out);
    return OpStatus::Ok;
}

// ---------------- 模型公共读取（以 mid = 自增 id 为唯一标识）----------------

bool getModelInfo(long long mid, ModelRow* out, std::string* err) {
    if (err) err->clear();
    if (mid <= 0) { if (err) *err = "getModelInfo: mid 无效"; return false; }
    midware::ModelRow r;
    if (!midware::Store::instance().modelById(mid, &r)) {
        if (err) *err = "模型不存在: " + std::to_string(mid);
        return false;
    }
    if (out) {
        ModelRow m;
        m.mid = r.mid; m.provider_id = r.provider_id; m.model_id = r.model_id;
        m.display_name = r.display_name; m.model_type = r.model_type;
        m.is_default = r.is_default; m.status = r.status;
        m.context_window = r.context_window; m.max_output = r.max_output;
        m.pricing = r.pricing; m.extra = r.extra; m.sort_order = r.sort_order;
        m.created_at = r.created_at; m.updated_at = r.updated_at;
        *out = m;
    }
    return true;
}

std::string getModelName(long long mid, std::string* err) {
    ModelRow m;
    if (!getModelInfo(mid, &m, err)) return std::string();
    return m.model_id;
}

std::string getModelDisplayName(long long mid, std::string* err) {
    ModelRow m;
    if (!getModelInfo(mid, &m, err)) return std::string();
    return m.display_name.empty() ? m.model_id : m.display_name;
}

long long findMidByModelName(const std::string& modelName, std::string* err) {
    if (err) err->clear();
    if (modelName.empty()) { if (err) *err = "findMidByModelName: modelName 为空"; return 0; }
    auto& st = midware::Store::instance();
    long long bestMid = 0;
    int bestDefault = 0, bestSort = 0;
    for (const auto& p : st.listProviders()) {
        for (const auto& m : st.listModels(p.id)) {
            if (m.model_id != modelName || m.status == 0) continue;
            if (bestMid == 0) { bestMid = m.mid; bestDefault = m.is_default; bestSort = m.sort_order; continue; }
            // 跨供应商同名：默认模型优先，其次 sort_order 小、mid 小（与 resolveChatModel 同口径）
            if (m.is_default != bestDefault) {
                if (m.is_default > bestDefault) { bestMid = m.mid; bestDefault = m.is_default; bestSort = m.sort_order; }
                continue;
            }
            if (m.sort_order != bestSort) { if (m.sort_order < bestSort) { bestMid = m.mid; bestSort = m.sort_order; } continue; }
            if (m.mid < bestMid) bestMid = m.mid;
        }
    }
    if (bestMid == 0 && err) *err = "模型不在模型库中（或已停用）: " + modelName;
    return bestMid;
}

}  // namespace midware::provider_store
