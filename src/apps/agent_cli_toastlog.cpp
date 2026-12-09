// apps/agent_cli_toastlog.cpp —— agent_cli 提示日志只读查询的实现（registry.db.toast_log）
// 界面提示已取消显示 ⇒ 提示文案的唯一去处就是这张表；本命令是它的查看入口。
#include "agent_cli_toastlog.h"

#include "storage/product/bridge/facade/storage.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace agent_cli {

namespace {

using agent::storage::model::entity::ToastLogRow;

/// 把毫秒时间戳格式化成可读时间（本地时区 YYYY-MM-DD HH:MM:SS.mmm）。
/// 参数：ts = 毫秒时间戳（<=0 = 未知）。
std::string formatTs(long long ts) {
    if (ts <= 0) return "-";
    const std::time_t sec = static_cast<std::time_t>(ts / 1000);
    std::tm tmv{};
#ifdef _WIN32
    if (localtime_s(&tmv, &sec) != 0) return "-";
#else
    if (localtime_r(&sec, &tmv) == nullptr) return "-";
#endif
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec,
                  static_cast<int>(ts % 1000));
    return std::string(buf);
}

/// 打印一行提示日志（时间 级别 分类 来源 正文 [附加]）。
/// 参数：r = 日志行。
void printRow(const ToastLogRow& r) {
    std::printf("%s  %-5s %-14s %-8s %s", formatTs(r.ts).c_str(),
                r.level.c_str(), r.category.c_str(), r.source.c_str(), r.message.c_str());
    if (!r.extra.empty()) std::printf("  [%s]", r.extra.c_str());
    std::printf("\n");
}

}  // namespace

bool isToastLogFlag(const std::string& flag) {
    return flag == "--toast-log";
}

bool parseToastLogCmd(const std::string& flag, const std::vector<std::string>& argv,
                      size_t* i, ToastLogArgs* out) {
    out->active = true;
    const size_t n = argv.size();
    size_t j = *i + 1;
    while (j < n) {
        const std::string& s = argv[j];
        if (s == "--category") {
            if (j + 1 >= n) {
                out->error = "--toast-log --category 需要分类名";
                return false;
            }
            out->category = argv[j + 1];
            j += 2;
            continue;
        }
        if (!s.empty() && s[0] != '-') {
            out->limit = std::atoi(s.c_str());
            if (out->limit <= 0) {
                out->error = "--toast-log 条数必须是正整数";
                return false;
            }
            ++j;
            continue;
        }
        break;
    }
    *i = j - 1;
    return true;
}

int runToastLogCmd(const ToastLogArgs& args, const std::string& storage_path, std::string* err) {
    std::string e;
    if (!agent::storage::Storage::instance().open(storage_path, &e)) {
        if (err) *err = "存储打开失败: " + e;
        return 2;
    }
    int rc = 0;
    {
        auto& store = agent::storage::Storage::instance().toastLogs();
        const auto rows = store.listByCategory(args.category, args.limit, &e);
        if (!e.empty()) {
            if (err) *err = "查询失败: " + e;
            rc = 5;
        } else if (rows.empty()) {
            std::printf("(无提示日志)\n");
        } else {
            for (const auto& r : rows) printRow(r);
        }
    }
    agent::storage::Storage::instance().close();
    return rc;
}

std::string toastLogUsage() {
    return "提示日志子命令（只读 registry.db.toast_log）：\n"
           "  --toast-log [条数] [--category <分类>]   查最近的提示/事件日志（默认 50 条）\n"
           "例：agent_cli --toast-log 20\n"
           "     agent_cli --toast-log --category render_crash\n";
}

}  // namespace agent_cli
