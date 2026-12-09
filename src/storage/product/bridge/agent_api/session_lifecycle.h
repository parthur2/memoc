// product/bridge/agent_api/session_lifecycle.h —— 会话生命周期封装
// begin(): 建 conversationlist 行(status=1);end(): 更新 status。
// 不重复实现 status 写穿(底层 store.updateStatus 已实现)。
#pragma once

#include <string>

namespace agent::storage::product::bridge {

class SessionLifecycle {
public:
    SessionLifecycle() = default;

    // 创建一个新会话(若 conv_id 已存在则复用)
    // 成功返回 rowid;失败 0 且 *err 非空。
    long long begin(long long pid,
                    const std::string& conv_id,
                    const std::string& title,
                    const std::string& cwd,
                    std::string* err);

    // 结束会话(status=2 = closed;1 = active;0 = suspended)
    bool end(long long pid,
             long long rowid,
             int status,
             std::string* err);

    // 取会话 rowid(从 conversationlist 按 conversationId 查)
    long long rowidByConv(long long pid,
                           const std::string& conv_id,
                           std::string* err);

    // Worker-6:写会话扩展配置(JSON:title_locked/agent_name/cwd/window_id/mcp_status)
    // 走 SessionStore::setConfig(commit 2 midware_api 也暴露了同名 API,
    // 这里给 agent 业务侧一个不绕 midware 的入口)
    bool setConfig(long long pid,
                   long long rowid,
                   const std::string& config_json,
                   std::string* err);
};

}  // namespace agent::storage::product::bridge
