// storage/db/routing/pid_ws_map.cpp —— pid ↔ wsId 映射实现
#include "storage/db/routing/pid_ws_map.h"

namespace agent::storage::db {

void PidWsMap::bind(long long pid, long long ws_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    pid_to_ws_[pid] = ws_id;
}

long long PidWsMap::resolve(long long pid) const {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = pid_to_ws_.find(pid);
    return (it == pid_to_ws_.end()) ? 0 : it->second;
}

}  // namespace agent::storage::db