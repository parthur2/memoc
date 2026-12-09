// project_bridge_model.cpp —— 模型库域：供应商 / 端点 / 模型的增删改查，以及远端模型拉取与连通性测试。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/registry_store.h"
#include "../config/agent_config.h"
#include "../_util/text_truncate.h"
#include "../config/ui_config.h"
#include "../exec/desktop_shell.h"  // M9：窗口标题更新（与窗口层解耦的 sink）
#include "../config/session_store.h"  // M11：sweep_now 保留期清扫
#include "../config/provider_store.h" // 模型供应商 / 端点 / 模型库门面（存 registry.db）
#include "../uipc/model_cmd.h"         // 模型管理 12 条命令的**唯一词表**（命令名 / 字段名 / reason）
#include "model_url.h"                 // modelsEndpointOf：聊天端点 → models 端点（纯函数）
#include "support/http_client.h"       // llm_fetch_models 的 GET
#include "support/text_util.h"

#include "support/json_mini.h"   // 真源路径（不走 build/shim 副本，避免同 TU 双份定义）

#include <cmath>
#include <chrono>    // llm_test_chat 的耗时（elapsed_ms）
#include <cstdint>   // intptr_t（ShellExecuteW 的返回值判据）
#include <cstdlib>
#include <algorithm> // std::sort（cmdListDir 排序目录在前 → 字典序）
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>            // ShellExecuteW
#include <shlobj.h>              // pick_folder：IFileDialog / SHCreateItemFromParsingName
#endif

namespace midware {

// ---------------- 模型管理：供应商 / 端点 / 模型（命令名与字段名唯一词表 = uipc/model_cmd.h）----------------
// 为什么走全局通道：模型库是**跨项目共享**的资产，不隶属任何会话 ⇒ 没有 sid 可传，
//   第 5 参用哨兵 '__global__'，与上面的 read_ui_config / sweep_now 同信封。
// 存储真源 = registry.db 的 providers / api_endpoints / models；本层**不 include
//   storage/*.h**，一律经 provider_store 门面访问（纪律见 provider_store.h 文件头）。
// 🔴 业务态（NotFound / NameTaken / Invalid）**不是**"统一失败"：前端要据 reason 弹不同
//    提示（供应商不存在 / 标识已被占用 / 字段非法），只有 Error 是内部故障。把它们折叠
//    成一个 "failed" 会让用户不知道该去改哪一格。

// 库是惰性打开的；打不开必须**如实回失败**，不能回"查到 0 条"（那等于告诉用户模型库是空的）。
bool openModelStore(int reqId, std::string& failJson) {
    std::string e;
    if (provider_store::ensureOpen(&e)) return true;
    failJson = errRes(e.empty() ? "模型库打开失败" : e, reqId);
    return false;
}

// 业务态 → 失败回包：reason 一律由 provider_store::reasonOf 转（唯一口径，不在这里手写字符串）。
std::string statusErr(provider_store::OpStatus st, const std::string& err,
                      const std::string& what, int reqId) {
    const char* reason = provider_store::reasonOf(st);
    return errRes(err.empty() ? (what + " 失败：" + reason) : err, reqId, reason);
}

// 空串按"没传"处理：前端把某格清空时不该把库里的契约默认值冲成空串。
std::string getStrOr(const Value& o, const std::string& key, const std::string& dflt) {
    const std::string s = getStr(o, key);
    return s.empty() ? dflt : s;
}

// ---- 行序列化（字段名逐字取 model_cmd.h，前端 reducer 直接吃这些键）----

Value providerVal(const provider_store::ProviderRow& p) {
    Value o = obj();
    o.obj[mcmd::kMFId]          = num(p.id);
    o.obj[mcmd::kMFName]        = str(p.name);
    o.obj[mcmd::kMFDisplayName] = str(p.display_name);
    o.obj[mcmd::kMFIcon]        = str(p.icon);
    o.obj[mcmd::kMFApiType]     = str(p.api_type);
    o.obj[mcmd::kMFBaseUrl]     = str(p.base_url);
    o.obj[mcmd::kMFApiKey]      = str(p.api_key);
    o.obj[mcmd::kMFApiFormat]   = str(p.api_format);
    o.obj[mcmd::kMFStatus]      = num(p.status);
    o.obj[mcmd::kMFSortOrder]   = num(p.sort_order);
    o.obj[mcmd::kMFExtra]       = str(p.extra);
    o.obj[mcmd::kMFCreatedAt]   = num(p.created_at);
    o.obj[mcmd::kMFUpdatedAt]   = num(p.updated_at);
    return o;
}

Value endpointVal(const provider_store::EndpointRow& e) {
    Value o = obj();
    o.obj[mcmd::kMFId]         = num(e.id);
    o.obj[mcmd::kMFProviderId] = num(e.provider_id);
    o.obj[mcmd::kMFPath]       = str(e.path);
    o.obj[mcmd::kMFLabel]      = str(e.label);
    o.obj[mcmd::kMFApiType]    = str(e.api_type);
    o.obj[mcmd::kMFIsDefault]  = num(e.is_default);
    o.obj[mcmd::kMFStatus]     = num(e.status);
    o.obj[mcmd::kMFSortOrder]  = num(e.sort_order);
    return o;
}

Value modelVal(const provider_store::ModelRow& m) {
    Value o = obj();
    o.obj[mcmd::kMFMid]            = num(m.mid);
    o.obj[mcmd::kMFProviderId]      = num(m.provider_id);
    o.obj[mcmd::kMFModelId]         = str(m.model_id);
    o.obj[mcmd::kMFDisplayName]     = str(m.display_name);
    o.obj[mcmd::kMFModelType]       = str(m.model_type);
    o.obj[mcmd::kMFIsDefault]       = num(m.is_default);
    o.obj[mcmd::kMFStatus]          = num(m.status);
    o.obj[mcmd::kMFContextWindow]   = num(m.context_window);
    o.obj[mcmd::kMFMaxOutput]       = num(m.max_output);
    o.obj[mcmd::kMFPricing]         = str(m.pricing);
    o.obj[mcmd::kMFExtra]           = str(m.extra);
    o.obj[mcmd::kMFSortOrder]       = num(m.sort_order);
    o.obj[mcmd::kMFCreatedAt]       = num(m.created_at);
    o.obj[mcmd::kMFUpdatedAt]       = num(m.updated_at);
    return o;
}

// ---- 载荷解析（入参对象 → New* 结构）----

provider_store::NewProvider newProviderFrom(const Value& v) {
    provider_store::NewProvider p;
    p.name         = getStr(v, mcmd::kMFName);
    p.display_name = getStr(v, mcmd::kMFDisplayName);
    p.icon         = getStr(v, mcmd::kMFIcon);
    p.api_type     = getStrOr(v, mcmd::kMFApiType, p.api_type);
    p.base_url     = getStr(v, mcmd::kMFBaseUrl);
    p.api_key      = getStr(v, mcmd::kMFApiKey);
    p.api_format   = getStrOr(v, mcmd::kMFApiFormat, p.api_format);
    p.sort_order   = static_cast<int>(getLL(v, mcmd::kMFSortOrder, 0));
    p.extra        = getStrOr(v, mcmd::kMFExtra, p.extra);
    return p;
}

provider_store::NewEndpoint newEndpointFrom(const Value& v) {
    provider_store::NewEndpoint e;
    e.provider_id = getLL(v, mcmd::kMFProviderId);
    e.path        = getStr(v, mcmd::kMFPath);
    e.label       = getStr(v, mcmd::kMFLabel);
    e.api_type    = getStrOr(v, mcmd::kMFApiType, e.api_type);
    e.is_default  = static_cast<int>(getLL(v, mcmd::kMFIsDefault, 0));
    e.sort_order  = static_cast<int>(getLL(v, mcmd::kMFSortOrder, 0));
    return e;
}

provider_store::NewModel newModelFrom(const Value& v) {
    provider_store::NewModel m;
    m.provider_id      = getLL(v, mcmd::kMFProviderId);
    m.model_id         = getStr(v, mcmd::kMFModelId);
    m.display_name     = getStr(v, mcmd::kMFDisplayName);
    m.model_type       = getStrOr(v, mcmd::kMFModelType, m.model_type);
    m.is_default       = static_cast<int>(getLL(v, mcmd::kMFIsDefault, 0));
    m.context_window   = getLL(v, mcmd::kMFContextWindow, 0);
    m.max_output       = getLL(v, mcmd::kMFMaxOutput, 0);
    m.pricing          = getStrOr(v, mcmd::kMFPricing, m.pricing);
    m.extra            = getStrOr(v, mcmd::kMFExtra, m.extra);
    m.sort_order       = static_cast<int>(getLL(v, mcmd::kMFSortOrder, 0));
    return m;
}

// ---- 命令实现 ----

// provider_list —— 无参。
std::string cmdProviderList(int reqId) {
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::vector<Value> rows;
    for (const auto& p : provider_store::listProviders()) rows.push_back(providerVal(p));
    Value o = obj();
    o.obj[mcmd::kMFProviders] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// provider_save { provider: {...} } —— name 撞 UNIQUE ⇒ NameTaken（不覆写）。
std::string cmdProviderSave(const Value& a, int reqId) {
    const Value* pv = a.get(mcmd::kMFProvider);
    if (!pv || !pv->isObject())
        return errRes("provider_save: 缺 provider 对象", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    provider_store::ProviderRow row;
    std::string e;
    const auto st = provider_store::saveProvider(newProviderFrom(*pv), &row, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "provider_save", reqId);
    Value o = obj();
    o.obj[mcmd::kMFProvider] = providerVal(row);
    return okRes(std::move(o), reqId);
}

// provider_update { id, provider } —— 全量覆盖（表单整张提交）；id 不存在 ⇒ NotFound。
std::string cmdProviderUpdate(const Value& a, int reqId) {
    const long long id = getLL(a, mcmd::kMFId);
    const Value* pv = a.get(mcmd::kMFProvider);
    if (id <= 0 || !pv || !pv->isObject())
        return errRes("provider_update: 缺 id / provider", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    provider_store::ProviderRow row;
    std::string e;
    const auto st = provider_store::updateProvider(id, newProviderFrom(*pv), &row, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "provider_update", reqId);
    Value o = obj();
    o.obj[mcmd::kMFProvider] = providerVal(row);
    return okRes(std::move(o), reqId);
}

// provider_delete { id } —— 级联删它的端点与模型（FK ON DELETE CASCADE）。
std::string cmdProviderDelete(const Value& a, int reqId) {
    const long long id = getLL(a, mcmd::kMFId);
    if (id <= 0) return errRes("provider_delete: 缺 id", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::string e;
    const auto st = provider_store::deleteProvider(id, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "provider_delete", reqId);
    return okRes(obj(), reqId);
}

// 🔴 本命令**要求** provider_id > 0（<=0 一律按缺参打回，reason=invalid）。
std::string cmdEndpointList(const Value& a, int reqId) {
    const long long pid = getLL(a, mcmd::kMFProviderId);
    if (pid <= 0) return errRes("endpoint_list: 缺 provider_id", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::vector<Value> rows;
    for (const auto& e : provider_store::listEndpoints(pid)) rows.push_back(endpointVal(e));
    Value o = obj();
    o.obj[mcmd::kMFEndpoints] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// endpoint_save { endpoint: {...} } —— UPSERT：(provider_id, path) 唯一。
std::string cmdEndpointSave(const Value& a, int reqId) {
    const Value* ev = a.get(mcmd::kMFEndpoint);
    if (!ev || !ev->isObject())
        return errRes("endpoint_save: 缺 endpoint 对象", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    provider_store::EndpointRow row;
    std::string e;
    const auto st = provider_store::saveEndpoint(newEndpointFrom(*ev), &row, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "endpoint_save", reqId);
    Value o = obj();
    o.obj[mcmd::kMFEndpoint] = endpointVal(row);
    return okRes(std::move(o), reqId);
}

// endpoint_delete { id }
std::string cmdEndpointDelete(const Value& a, int reqId) {
    const long long id = getLL(a, mcmd::kMFId);
    if (id <= 0) return errRes("endpoint_delete: 缺 id", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::string e;
    const auto st = provider_store::deleteEndpoint(id, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "endpoint_delete", reqId);
    return okRes(obj(), reqId);
}

// model_list { provider_id }
std::string cmdModelList(const Value& a, int reqId) {
    const long long pid = getLL(a, mcmd::kMFProviderId);
    if (pid <= 0) return errRes("model_list: 缺 provider_id", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::vector<Value> rows;
    for (const auto& m : provider_store::listModels(pid)) rows.push_back(modelVal(m));
    Value o = obj();
    o.obj[mcmd::kMFModels] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// model_list_all —— 无参：provider_id=0 在 listModels 里就是"全部"。
// 🔴 不能复用 cmdModelList（它要求 provider_id>0，"全部"会被当成缺参打回），
//    这里的遍历是唯一一份：两份遍历迟早漂（一份排序、一份不排序）。
std::string cmdModelListAll(int reqId) {
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::vector<Value> rows;
    for (const auto& m : provider_store::listModels(0)) rows.push_back(modelVal(m));
    Value o = obj();
    o.obj[mcmd::kMFModels] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// model_save { model: {...} } —— UPSERT：以 (provider_id, model_id) 为唯一键，
//   🔴 不换行 mid（会话里存着 models.mid，换 mid 会让历史会话解析不到模型）。
std::string cmdModelSave(const Value& a, int reqId) {
    const Value* mv = a.get(mcmd::kMFModel);
    if (!mv || !mv->isObject())
        return errRes("model_save: 缺 model 对象", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    provider_store::ModelRow row;
    std::string e;
    const auto st = provider_store::saveModel(newModelFrom(*mv), &row, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "model_save", reqId);
    Value o = obj();
    o.obj[mcmd::kMFModel] = modelVal(row);
    return okRes(std::move(o), reqId);
}

// model_delete { mid }
std::string cmdModelDelete(const Value& a, int reqId) {
    const long long mid = getLL(a, mcmd::kMFMid);
    if (mid <= 0) return errRes("model_delete: 缺 mid", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::string e;
    const auto st = provider_store::deleteModel(mid, &e);
    if (st != provider_store::OpStatus::Ok) return statusErr(st, e, "model_delete", reqId);
    return okRes(obj(), reqId);
}

// model_delete_by_ids { mids: [n] } —— 一次调用一次写库（循环 deleteModel 会每条触发一次回写）。
std::string cmdModelDeleteByIds(const Value& a, int reqId) {
    const Value* iv = a.get(mcmd::kMFMids);
    std::vector<long long> mids;
    if (iv && iv->isArray())
        for (const auto& it : iv->arr) mids.push_back(static_cast<long long>(it.num));
    if (mids.empty()) return errRes("model_delete_by_ids: 缺 mids", reqId, mcmd::kMReasonInvalid);
    std::string fail;
    if (!openModelStore(reqId, fail)) return fail;
    std::string e;
    const int n = provider_store::deleteModelsByIds(mids, &e);
    if (n < 0) return errRes(e.empty() ? "model_delete_by_ids 失败" : e, reqId);
    Value o = obj();
    o.obj[mcmd::kMFDeleted] = num(n);
    return okRes(std::move(o), reqId);
}

/** 去掉首尾空白 —— 从控制台复制 key 常带换行/空格，塞进 `Authorization: Bearer <key>` 一律 401 */
std::string trimCopy(const std::string& s) {
    const auto isSpace = [](char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    };
    size_t b = 0, e = s.size();
    while (b < e && isSpace(s[b])) ++b;
    while (e > b && isSpace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// llm_fetch_models { endpoint, api_key } —— 从供应商的 models 端点拉可用模型 id。
//   🔴 只回「拉取失败」这种笼统话是没用的：缺 `/v1` 与 key 错在用户眼里长得一模一样。
std::string cmdFetchModels(const Value& a, int reqId) {
    const std::string endpoint = getStr(a, mcmd::kMFEndpoint);
    if (endpoint.empty())
        return errRes("llm_fetch_models: 缺 endpoint", reqId, mcmd::kMReasonInvalid);
    const std::string apiKey = trimCopy(getStr(a, mcmd::kMFApiKey));

    const std::string url = modelsEndpointOf(endpoint);
    const auto fetchErr = [&](const std::string& why, long long status) {
        Value o = obj();
        o.obj["ok"] = boolean(false);
        o.obj["msg"] = str(why);
        o.obj["reason"] = str(std::string(mcmd::kMReasonFetchFailed));
        o.obj["url"] = str(url);
        o.obj["http_status"] = num(status);
        return res(std::move(o), reqId);
    };

    const agent::http::Response r = agent::http::getJson(url, apiKey, 15);
    if (!r.ok) {
        const std::string why = r.error.empty() ? ("HTTP " + std::to_string(r.status)) : r.error;
        return fetchErr("拉取模型列表失败：" + why, r.status);
    }
    std::vector<std::string> ids;
    try {
        const Value j = json_mini::parse(r.body);
        if (const Value* d = j.get("data"); d && d->isArray()) {
            for (const auto& it : d->arr)
                if (const Value* idv = it.get("id"); idv && idv->type == Value::String)
                    ids.push_back(idv->str);
        }
    } catch (const std::exception& ex) {
        return fetchErr(std::string("解析模型列表失败：") + ex.what(), r.status);
    }
    Value o = obj();
    o.obj[mcmd::kMFModels] = arrOf(strs(ids));
    return okRes(std::move(o), reqId);
}

// llm_test_chat { endpoint, api_key, api_type, model } —— 真发一条最小 chat 请求。
//   🔴 为什么不用 models 端点做连通性判据：很多供应商**不开放 /models**
std::string cmdTestChat(const Value& a, int reqId) {
    const std::string endpoint = getStr(a, mcmd::kMFEndpoint);
    if (endpoint.empty())
        return errRes("llm_test_chat: 缺 endpoint", reqId, mcmd::kMReasonInvalid);
    const std::string apiKey = trimCopy(getStr(a, mcmd::kMFApiKey));
    const std::string apiType = getStr(a, mcmd::kMFApiType);
    std::string model = getStr(a, mcmd::kMFModel);
    if (model.empty()) model = "memoc-connectivity-probe";

    Value body = obj();
    body.obj["model"] = str(model);
    body.obj["max_tokens"] = num(1);
    Value msgs = arr();
    Value m0 = obj();
    m0.obj["role"] = str(std::string("user"));
    m0.obj["content"] = str(std::string("ping"));
    msgs.arr.push_back(std::move(m0));
    body.obj["messages"] = std::move(msgs);
    if (apiType != "anthropic") body.obj["stream"] = boolean(false);

    const auto t0 = std::chrono::steady_clock::now();
    const agent::http::Response r =
        agent::http::postJson(endpoint, json_mini::dump(body), apiKey, 25);
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0).count();

    Value o = obj();
    o.obj["url"] = str(endpoint);
    o.obj["http_status"] = num(r.status);
    o.obj["elapsed_ms"] = num(ms);
    if (!r.ok) {
        o.obj["ok"] = boolean(false);
        o.obj["reason"] = str(std::string(mcmd::kMReasonFetchFailed));
        o.obj["msg"] = str(r.error.empty() ? ("HTTP " + std::to_string(r.status)) : r.error);
        return res(std::move(o), reqId);
    }
    return okRes(std::move(o), reqId);
}

}  // namespace midware
