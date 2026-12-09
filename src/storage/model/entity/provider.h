// model/entity/provider.h —— 模型供应商/端点/模型行结构
// 对应 registry.db.providers / api_endpoints / models 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct ProviderRow {
    long long   id = 0;
    std::string name, display_name, icon;
    std::string api_type = "openai", base_url, api_key;
    std::string api_format = "chat_completions";
    int         status = 1, sort_order = 0;
    std::string extra = "{}";
    long long   created_at = 0, updated_at = 0;

    static ProviderRow fromRawRow(const db::RawRow& r);
    static std::vector<ProviderRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

struct EndpointRow {
    long long   id = 0, provider_id = 0;
    std::string path, label, api_type = "openai";
    int         is_default = 0, status = 1, sort_order = 0;

    static EndpointRow fromRawRow(const db::RawRow& r);
    static std::vector<EndpointRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

struct ModelRow {
    // 🔴 mid = 模型行主键（registry.db models.mid，自增）。
    //    全仓「模型唯一标识」一律用它；model_id 是**字符串模型名**（发给 LLM 用），两者不可混。
    long long   mid = 0, provider_id = 0;
    std::string model_id, display_name;
    std::string model_type = "text";
    int         is_default = 0, status = 1;
    long long   context_window = 0, max_output = 0;
    std::string pricing = "{}", extra = "{}";
    int         sort_order = 0;
    long long   created_at = 0, updated_at = 0;

    static ModelRow fromRawRow(const db::RawRow& r);
    static std::vector<ModelRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity