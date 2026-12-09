// midware/_util/midware_storage_toast.cpp —— midware 存储适配层:提示/事件日志(toast_log)
#include "midware/_util/midware_storage_impl.h"

#include "storage/model/entity/toast_log.h"

namespace midware {

long long Store::appendToastLog(std::string_view source, std::string_view category,
                                std::string_view level, std::string_view message,
                                std::string_view extra, std::string* err) {
    return agent::storage::Storage::instance().toastLogs()
        .append(source, category, level, message, extra, err);
}

std::vector<ToastLogRow> Store::listToastLogs(int limit, std::string_view category,
                                               std::string* err) {
    auto rows = agent::storage::Storage::instance().toastLogs()
                    .listByCategory(category, limit, err);
    std::vector<ToastLogRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        ToastLogRow t;
        t.id = r.id;
        t.ts = r.ts;
        t.source = r.source;
        t.category = r.category;
        t.level = r.level;
        t.message = r.message;
        t.extra = r.extra;
        out.push_back(std::move(t));
    }
    return out;
}

}  // namespace midware
