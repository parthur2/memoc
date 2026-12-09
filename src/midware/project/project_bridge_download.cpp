// midware/project/project_bridge_download.cpp —— 下载管理桥命令（列表/入队/暂停/继续/删除/清空/打开）
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../_util/midware_download.h"

#include "download/manager/dl_manager.h"

#include <string>
#include <vector>

namespace midware {

namespace {

using agent::download::manager::DownloadRow;

/// 一条下载记录 → JSON（字段名与前端 download.js 逐字对齐）。
Value rowVal(const DownloadRow& r) {
    Value o = obj();
    o.obj["id"] = num(r.id);
    o.obj["url"] = str(r.url);
    o.obj["file_name"] = str(r.fileName);
    o.obj["file_path"] = str(r.filePath);
    o.obj["dir_path"] = str(r.dirPath);
    o.obj["tag"] = str(r.tag);
    o.obj["state"] = str(r.state);
    o.obj["total_bytes"] = num(r.totalBytes);
    o.obj["downloaded_bytes"] = num(r.downloadedBytes);
    o.obj["speed"] = num(r.speed);
    o.obj["error"] = str(r.error);
    o.obj["file_deleted"] = num(r.fileDeleted);
    o.obj["created_at"] = str(r.createdAt);
    o.obj["updated_at"] = str(r.updatedAt);
    o.obj["finished_at"] = str(r.finishedAt);
    return o;
}

/// 统一的「按 id 操作」入参校验。
bool needId(const Value& a, long long* id) {
    *id = getLL(a, "id", 0);
    return *id > 0;
}

}  // namespace

// download_list —— 全部下载记录（前端按 state 自己分三类 tab）。
std::string cmdDownloadList(int reqId) {
    std::string err;
    const std::vector<DownloadRow> rows = downloadManager().list("", &err);
    if (!err.empty()) return errRes(err, reqId);
    Value items = arr();
    for (const auto& r : rows) items.arr.push_back(rowVal(r));
    Value o = obj();
    o.obj["items"] = items;
    return okRes(std::move(o), reqId);
}

// download_enqueue { url, file_name?, tag?, expected_size? } —— 入队并开始下载。
std::string cmdDownloadEnqueue(const Value& a, int reqId) {
    agent::download::manager::DownloadRequest req;
    req.url = getStr(a, "url");
    req.fileName = getStr(a, "file_name");
    req.tag = getStr(a, "tag");
    req.expectedSize = getLL(a, "expected_size", -1);
    if (req.url.empty()) return errRes("download_enqueue: 缺 url", reqId);
    std::string err;
    const long long id = downloadManager().enqueue(req, &err);
    if (id <= 0) return errRes(err.empty() ? "入队失败" : err, reqId);
    Value o = obj();
    o.obj["id"] = num(id);
    return okRes(std::move(o), reqId);
}

// download_pause { id } —— 暂停（保留已下字节，可继续）。
std::string cmdDownloadPause(const Value& a, int reqId) {
    long long id = 0;
    if (!needId(a, &id))
        return errRes("download_pause: 缺 id", reqId);
    std::string err;
    if (!downloadManager().pause(id, &err)) return errRes(err.empty() ? "暂停失败" : err, reqId);
    Value o = obj();
    o.obj["id"] = num(id);
    o.obj["ok"] = boolean(true);
    return okRes(std::move(o), reqId);
}

// download_resume { id } —— 继续（从断点续传）。
std::string cmdDownloadResume(const Value& a, int reqId) {
    long long id = 0;
    if (!needId(a, &id))
        return errRes("download_resume: 缺 id", reqId);
    std::string err;
    if (!downloadManager().resume(id, &err)) return errRes(err.empty() ? "继续失败" : err, reqId);
    Value o = obj();
    o.obj["id"] = num(id);
    o.obj["ok"] = boolean(true);
    return okRes(std::move(o), reqId);
}

// download_delete { id, delete_file } —— 移入垃圾箱；delete_file 决定是否删本地文件。
std::string cmdDownloadDelete(const Value& a, int reqId) {
    long long id = 0;
    if (!needId(a, &id))
        return errRes("download_delete: 缺 id", reqId);
    const bool deleteFile = getLL(a, "delete_file", 0) != 0;
    std::string err;
    if (!downloadManager().remove(id, deleteFile, &err))
        return errRes(err.empty() ? "删除失败" : err, reqId);
    Value o = obj();
    o.obj["id"] = num(id);
    o.obj["ok"] = boolean(true);
    return okRes(std::move(o), reqId);
}

// download_clear_trash {} —— 清空垃圾箱（永久删除记录 + 残留文件）。
std::string cmdDownloadClearTrash(int reqId) {
    int removed = 0;
    std::string err;
    if (!downloadManager().clearTrash(&removed, &err))
        return errRes(err.empty() ? "清空失败" : err, reqId);
    Value o = obj();
    o.obj["removed"] = num(removed);
    o.obj["ok"] = boolean(true);
    return okRes(std::move(o), reqId);
}

// download_open { id } —— 在资源管理器打开该下载所在目录。
std::string cmdDownloadOpen(const Value& a, int reqId) {
    long long id = 0;
    if (!needId(a, &id))
        return errRes("download_open: 缺 id", reqId);
    std::string err;
    const DownloadRow row = downloadManager().get(id, &err);
    if (row.id <= 0) return errRes(err.empty() ? "下载记录不存在" : err, reqId);
    Value p = obj();
    p.obj["path"] = str(row.dirPath);
    return cmdRevealPath(p, reqId);
}

}  // namespace midware
