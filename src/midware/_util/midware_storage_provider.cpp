// midware/_util/midware_storage_provider.cpp —— midware 存储适配层:providers / endpoints / models
// 承载模型供给侧的增删改查与默认模型解析,1:1 走新 storage 的 provider store。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// ---- providers / endpoints / models(1:1 走新 ProviderStore)----
std::vector<ProviderRow> Store::listProviders() {
    auto& mm = agent::storage::Storage::instance().models();
    auto rows = agent::storage::Storage::instance().providers().listProviders();
    std::vector<ProviderRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        ProviderRow p;
        p.id = r.id; p.name = r.name; p.display_name = r.display_name; p.icon = r.icon;
        p.api_type = r.api_type; p.base_url = r.base_url; p.api_key = r.api_key;
        p.api_format = r.api_format; p.status = r.status; p.sort_order = r.sort_order;
        p.extra = r.extra; p.created_at = r.created_at; p.updated_at = r.updated_at;
        out.push_back(std::move(p));
    }
    (void)mm;
    return out;
}
std::vector<EndpointRow> Store::listEndpoints(long long provider_id) {
    auto rows = agent::storage::Storage::instance().providers().listEndpoints(provider_id);
    std::vector<EndpointRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        EndpointRow e;
        e.id = r.id; e.provider_id = r.provider_id; e.path = r.path; e.label = r.label;
        e.api_type = r.api_type; e.is_default = r.is_default; e.status = r.status;
        e.sort_order = r.sort_order;
        out.push_back(std::move(e));
    }
    return out;
}
std::vector<ModelRow> Store::listModels(long long provider_id) {
    auto rows = agent::storage::Storage::instance().providers().listModels(provider_id);
    std::vector<ModelRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        ModelRow m;
        m.mid = r.mid; m.provider_id = r.provider_id; m.model_id = r.model_id;
        m.display_name = r.display_name; m.model_type = r.model_type;
        m.is_default = r.is_default; m.status = r.status;
        m.context_window = r.context_window; m.max_output = r.max_output;
        m.pricing = r.pricing; m.extra = r.extra; m.sort_order = r.sort_order;
        m.created_at = r.created_at; m.updated_at = r.updated_at;
        out.push_back(std::move(m));
    }
    return out;
}
long long Store::saveProvider(ProviderRow* p, std::string* err) {
    agent::storage::model::entity::ProviderRow r;
    r.name = p->name; r.display_name = p->display_name; r.icon = p->icon;
    r.api_type = p->api_type; r.base_url = p->base_url; r.api_key = p->api_key;
    r.api_format = p->api_format; r.status = p->status; r.sort_order = p->sort_order;
    r.extra = p->extra;
    return agent::storage::Storage::instance().providers().saveProvider(r, err);
}
long long Store::saveEndpoint(EndpointRow* e, std::string* err) {
    agent::storage::model::entity::EndpointRow r;
    r.provider_id = e->provider_id; r.path = e->path; r.label = e->label;
    r.api_type = e->api_type; r.is_default = e->is_default; r.status = e->status;
    r.sort_order = e->sort_order;
    return agent::storage::Storage::instance().providers().saveEndpoint(r, err);
}
long long Store::saveModel(ModelRow* m, std::string* err) {
    agent::storage::model::entity::ModelRow r;
    r.provider_id = m->provider_id; r.model_id = m->model_id;
    r.display_name = m->display_name; r.model_type = m->model_type;
    r.is_default = m->is_default; r.status = m->status;
    r.context_window = m->context_window; r.max_output = m->max_output;
    r.pricing = m->pricing; r.extra = m->extra; r.sort_order = m->sort_order;
    return agent::storage::Storage::instance().providers().saveModel(r, err);
}
bool Store::updateProvider(ProviderRow* p, std::string* err) {
    agent::storage::model::entity::ProviderRow r;
    r.id = p->id; r.name = p->name; r.display_name = p->display_name; r.icon = p->icon;
    r.api_type = p->api_type; r.base_url = p->base_url; r.api_key = p->api_key;
    r.api_format = p->api_format; r.status = p->status; r.sort_order = p->sort_order;
    r.extra = p->extra;
    return agent::storage::Storage::instance().providers().updateProvider(r, err);
}
bool Store::updateEndpoint(EndpointRow* e, std::string* err) {
    // 新 ProviderStore 没暴露 updateEndpoint;raw SQL 实现(主进程只在 cmdSetProviderEndpoint 调)
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string er;
    int rc = reg.execute(
        "UPDATE api_endpoints SET provider_id=?, path=?, label=?, api_type=?, is_default=?, "
        "                       status=?, sort_order=? WHERE id=?",
        {Param::n(e->provider_id), Param::t(e->path), Param::t(e->label), Param::t(e->api_type),
         Param::n(e->is_default), Param::n(e->status), Param::n(e->sort_order), Param::n(e->id)}, &er);
    if (rc < 0) { if (err) *err = er; return false; }
    return true;
}
bool Store::updateModel(ModelRow* m, std::string* err) {
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string er;
    int rc = reg.execute(
        "UPDATE models SET provider_id=?, model_id=?, display_name=?, model_type=?, is_default=?, "
        "                  status=?, context_window=?, max_output=?, pricing=?, extra=?, sort_order=? "
        " WHERE mid=?",
        {Param::n(m->provider_id), Param::t(m->model_id), Param::t(m->display_name),
         Param::t(m->model_type), Param::n(m->is_default), Param::n(m->status),
         Param::n(m->context_window), Param::n(m->max_output),
         Param::t(m->pricing), Param::t(m->extra), Param::n(m->sort_order), Param::n(m->mid)}, &er);
    if (rc < 0) { if (err) *err = er; return false; }
    return true;
}
bool Store::setModelDefault(long long mid, std::string* err) {
    // 全库仅 1 行可为 is_default=1（ux_models_default 部分唯一索引）⇒ 必须「先清后置」。
    return agent::storage::Storage::instance().providers().setDefaultModel(mid, err);
}
bool Store::deleteProvider(long long id, std::string* err) {
    return agent::storage::Storage::instance().providers().deleteProvider(id, err);
}
bool Store::deleteEndpoint(long long id, std::string* err) {
    return agent::storage::Storage::instance().providers().deleteEndpoint(id, err);
}
bool Store::deleteModel(long long mid, std::string* err) {
    return agent::storage::Storage::instance().providers().deleteModel(mid, err);
}
bool Store::providerById(long long id, ProviderRow* out) {
    auto rows = agent::storage::Storage::instance().providers().listProviders();
    for (auto& r : rows) if (r.id == id) {
        if (out) {
            *out = ProviderRow{};
            out->id = r.id; out->name = r.name; out->display_name = r.display_name;
            out->icon = r.icon; out->api_type = r.api_type; out->base_url = r.base_url;
            out->api_key = r.api_key; out->api_format = r.api_format; out->status = r.status;
            out->sort_order = r.sort_order; out->extra = r.extra;
            out->created_at = r.created_at; out->updated_at = r.updated_at;
        }
        return true;
    }
    return false;
}
bool Store::endpointById(long long id, EndpointRow* out) {
    // 新 ProviderStore 不支持跨 provider 查;全量扫(规模小,可接受)
    auto providers = agent::storage::Storage::instance().providers().listProviders();
    for (auto& p : providers) {
        for (auto& e : agent::storage::Storage::instance().providers().listEndpoints(p.id)) {
            if (e.id == id) {
                if (out) {
                    *out = EndpointRow{};
                    out->id = e.id; out->provider_id = e.provider_id;
                    out->path = e.path; out->label = e.label; out->api_type = e.api_type;
                    out->is_default = e.is_default; out->status = e.status;
                    out->sort_order = e.sort_order;
                }
                return true;
            }
        }
    }
    return false;
}
bool Store::modelById(long long mid, ModelRow* out) {
    auto providers = agent::storage::Storage::instance().providers().listProviders();
    for (auto& p : providers) {
        for (auto& m : agent::storage::Storage::instance().providers().listModels(p.id)) {
            if (m.mid == mid) {
                if (out) {
                    *out = ModelRow{};
                    out->mid = m.mid; out->provider_id = m.provider_id;
                    out->model_id = m.model_id; out->display_name = m.display_name;
                    out->model_type = m.model_type; out->is_default = m.is_default;
                    out->status = m.status; out->context_window = m.context_window;
                    out->max_output = m.max_output; out->pricing = m.pricing;
                    out->extra = m.extra; out->sort_order = m.sort_order;
                    out->created_at = m.created_at; out->updated_at = m.updated_at;
                }
                return true;
            }
        }
    }
    return false;
}
long long Store::providerNameOwner(const std::string& name) {
    auto rows = agent::storage::Storage::instance().providers().listProviders();
    for (auto& r : rows) if (r.name == name) return r.id;
    return 0;
}
ModelRow Store::resolveChatModel(long long provider_id, const std::string& model_id) {
    ModelRow best;
    for (auto& m : agent::storage::Storage::instance().providers().listModels(provider_id)) {
        if (m.model_id == model_id) { modelById(m.mid, &best); return best; }
        if (m.is_default) { modelById(m.mid, &best); }
    }
    return best;
}

// 该供应商的默认聊天端点路径（is_default=1 那条）—— 聊天请求拼在根地址后面。
// 🔴 只认 Chat Completions 端点：运行时只实现了 openai chat 协议，
//    默认端点若是 /v1/responses 之类 ⇒ 回退旧行为（base + /chat/completions）并留一行日志。
std::string defaultChatEndpointPath(long long provider_id, const std::string& base_url) {
    std::string def_path;
    for (const auto& e : Store::instance().listEndpoints(provider_id)) {
        if (e.is_default != 1) continue;
        def_path = e.path;
        break;
    }
    if (def_path.empty()) return std::string();
    const std::string suffix = "/chat/completions";
    if (def_path.size() < suffix.size()
        || def_path.compare(def_path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        memoc::util::logWarn("provider 默认端点不是 chat/completions（运行时只实现了 openai chat），"
                             "聊天回退 /chat/completions：" + def_path);
        return std::string();
    }
    return memoc::util::llmChatEndpointPath(def_path, base_url);
}

}  // namespace midware
