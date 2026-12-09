// midware/_util/toast_log_sink.cpp —— 提示/事件落库的统一公共入口实现
#include "midware/_util/toast_log_sink.h"

#include "midware/_util/midware_storage.h"
#include "support/warn_log.h"

namespace midware {

void logNotice(std::string_view source, std::string_view category, std::string_view level,
               std::string_view message, std::string_view extra) {
    std::string e;
    // 幂等开库：渲染进程崩溃这类事件可能发生在库还没开的时刻 ⇒ 先确保库开着。
    if (!Store::instance().ensureOpen(&e)) {
        memoc::util::logWarn("[toast_log] 开库失败: " + (e.empty() ? std::string("未知原因") : e));
        return;
    }
    if (Store::instance().appendToastLog(source, category, level, message, extra, &e) > 0) return;
    memoc::util::logWarn("[toast_log] 落库失败: " + (e.empty() ? std::string("未知原因") : e));
}

}  // namespace midware
