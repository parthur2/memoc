// file_change_tracker.cpp —— 文件改动收集公共组件实现
#include "support/file_change_tracker.h"

#include "support/path_util.h"

#include <algorithm>
#include <cstdio>
#include <map>

namespace memoc::util {

namespace {

// XML 转义（文本节点与属性值共用）。
std::string xmlEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            case '\'': o += "&apos;"; break;
            default: o += c;
        }
    }
    return o;
}

// 属性值：含空格 / 特殊字符时加引号。
std::string xmlAttr(const std::string& name, const std::string& value) {
    bool need_quote = value.empty();
    for (char c : value) {
        if (c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '=' || c == '<') {
            need_quote = true;
            break;
        }
    }
    if (!need_quote) return " " + name + "=" + value;
    return " " + name + "=\"" + xmlEscape(value) + "\"";
}

// 字节数 → KB 文本（≥100KB 取整；否则一位小数；整 KB 去掉 .0）。
std::string sizeKb(long long bytes) {
    if (bytes < 0) bytes = 0;
    double kb = (double)bytes / 1024.0;
    char buf[32];
    if (kb >= 100.0) {
        std::snprintf(buf, sizeof(buf), "%lldkb", (long long)(kb + 0.5));
        return buf;
    }
    if (kb > 0.0 && kb < 0.1) return "0.1kb";
    std::snprintf(buf, sizeof(buf), "%.1f", kb);
    std::string s = buf;
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.erase(s.size() - 2);
    return s + "kb";
}

// 聚合键：路径归一为正斜杠 + 小写（Windows 盘符/目录大小写不敏感）。
std::string aggKey(const std::string& path) {
    std::string k = path;
    for (char& c : k) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return k;
}

}  // namespace

std::string buildChangelistXml(const std::vector<FileChangeItem>& items) {
    std::map<std::string, FileChangeItem> uniq;
    std::vector<std::string> order;
    for (const auto& it : items) {
        if (it.path.empty()) continue;
        const std::string key = aggKey(it.path);
        auto found = uniq.find(key);
        if (found == uniq.end()) {
            uniq.emplace(key, it);
            order.push_back(key);
        } else {
            found->second.add_lines += it.add_lines;
            found->second.del_lines += it.del_lines;
            found->second.ok = it.ok;
            found->second.duration_ms = it.duration_ms;
            found->second.bytes_after = it.bytes_after;
            if (!it.last_update.empty()) found->second.last_update = it.last_update;
        }
    }
    std::string out = "<changelist>\n";
    for (const auto& key : order) {
        const FileChangeItem& a = uniq[key];
        out += "<filechange";
        out += xmlAttr("action", a.action);
        out += xmlAttr("ok", a.ok ? "true" : "false");
        if (!a.last_update.empty()) out += xmlAttr("lastupdate", a.last_update);
        out += xmlAttr("size", sizeKb(a.bytes_after));
        out += xmlAttr("addlines", std::to_string(a.add_lines));
        out += xmlAttr("removelines", std::to_string(a.del_lines));
        out += xmlAttr("ms", std::to_string(a.duration_ms));
        out += ">" + xmlEscape(a.path) + "</filechange>\n";
    }
    out += "</changelist>";
    return out;
}

bool isFileMutatingAction(const std::string& action) {
    if (action.size() < 5) return false;
    if (action.compare(0, 5, "file_") != 0) return false;
    // 只读工具不算「改文件」：file_read（读内容）/ file_dir（列目录）。
    // 🔴 file_dir 是只读的内置工具：不排除它 ⇒ 列一次目录就会在 changelist 里多出一条假改动。
    if (action.compare(0, 9, "file_read") == 0) return false;
    if (action.compare(0, 8, "file_dir") == 0) return false;
    return true;
}

void FileChangeTracker::snapshotBefore(const std::string& path, const std::string& action) {
    if (path.empty() || !isFileMutatingAction(action)) return;
    Snapshot snap;
    long long bytes = 0;
    int lines = 0;
    if (fileSizeLines(path, &bytes, &lines)) {
        snap.existed = true;
        snap.bytes = bytes;
        snap.lines = lines;
    }
    snaps_[aggKey(path)] = snap;
}

void FileChangeTracker::collectAfter(const std::string& path, const std::string& action,
                                     bool ok, long long ms) {
    if (path.empty() || !isFileMutatingAction(action)) return;
    const std::string key = aggKey(path);
    auto snapIt = snaps_.find(key);
    long long before_lines = 0;
    if (snapIt != snaps_.end()) before_lines = snapIt->second.lines;
    long long bytes = 0;
    int lines = 0;
    const bool exists = fileSizeLines(path, &bytes, &lines);
    FileChangeItem item;
    item.action = action;
    item.path = path;
    item.ok = ok;
    item.duration_ms = ms;
    item.bytes_after = exists ? bytes : 0;
    item.last_update = exists ? fileLastUpdate(path) : std::string();
    const long long after_lines = exists ? lines : 0;
    item.add_lines = after_lines > before_lines ? after_lines - before_lines : 0;
    item.del_lines = before_lines > after_lines ? before_lines - after_lines : 0;
    items_.push_back(item);
}

std::string FileChangeTracker::toXml() const {
    return buildChangelistXml(items_);
}

}  // namespace memoc::util
