// storage/db/routing/pid_ws_map.h —— pid ↔ workspace_id 映射（DbManager 内部成员）
// 注入式：Storage::open 全量注入一次；ensureProject / move_project 增量调。
#pragma once

#include <unordered_map>
#include <mutex>

namespace agent::storage::db {

class PidWsMap {
public:
    void bind(long long pid, long long ws_id);
    long long resolve(long long pid) const;  // 0 = 查不到

private:
    mutable std::mutex mtx_;
    std::unordered_map<long long, long long> pid_to_ws_;
};

}  // namespace agent::storage::db