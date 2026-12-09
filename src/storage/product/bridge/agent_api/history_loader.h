// product/bridge/agent_api/history_loader.h —— 历史消息拉取封装
// 业务方(Core/DialogSession)从新 storage::Storage 拉 round/messages。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/message.h"

namespace agent::storage::product::bridge {

class HistoryLoader {
public:
    HistoryLoader() = default;

    // 拉一个 conversation 的最近 N 条 messages,ascending=true 升序(false 降序)
    std::vector<agent::infra::Message> load(long long pid,
                                              long long rowid,
                                              int limit,
                                              bool ascending,
                                              std::string* err);

    // Worker-6:增量拉(从 since_ms 起),用于 TUI 流式订阅/重连时只拉新行
    // since_ms <= 0 时退化为全量(=原 load 语义)
    std::vector<agent::infra::Message> loadSince(long long pid,
                                                   long long rowid,
                                                   long long since_ms,
                                                   int limit,
                                                   bool ascending,
                                                   std::string* err);
};

}  // namespace agent::storage::product::bridge
