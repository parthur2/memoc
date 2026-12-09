// midware/_util/session_config.h —— 会话扩展配置(config 列 JSON)读写唯一入口
// conversationlist.config 列存会话元数据 JSON(title_locked / agent_name / cwd /
// window_id / mcp_status / state / model_id / edit_state)；解析与序列化都走 json_mini。
#pragma once

#include <string>
#include <string_view>

#include "utils/support/json_mini.h"

namespace midware {

class SessionConfig {
public:
    // 解析:空串 / 非法 JSON / 非对象 → 返回空对象
    static SessionConfig parse(std::string_view json);

    bool has(std::string_view key) const;
    std::string getStr(std::string_view key, std::string_view def = "") const;
    long long   getInt(std::string_view key, long long def = 0) const;
    bool        getBool(std::string_view key, bool def = false) const;

    void setStr(std::string_view key, std::string_view v);
    void setInt(std::string_view key, long long v);
    void setBool(std::string_view key, bool v);
    // 值是 JSON 文本时按 JSON 存(对象/数组),否则按普通字符串存
    void setJsonOrStr(std::string_view key, std::string_view text);
    void remove(std::string_view key);

    std::string toJson() const;

private:
    // 默认是空对象(不是 null):解析失败/非对象输入都退化成 "{}"
    json_mini::Value obj_ = json_mini::Value::makeObject();
};

}  // namespace midware
