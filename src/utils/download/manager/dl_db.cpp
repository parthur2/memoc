// dl_db.cpp —— download.db 建库与读写实现
#include "dl_db.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace agent::download::manager {

namespace {

const char* kSchemaSql = R"SQL(
CREATE TABLE IF NOT EXISTS download_items (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  url TEXT NOT NULL DEFAULT '',
  file_name TEXT NOT NULL DEFAULT '',
  file_path TEXT NOT NULL DEFAULT '',
  dir_path TEXT NOT NULL DEFAULT '',
  tag TEXT NOT NULL DEFAULT '',
  state TEXT NOT NULL DEFAULT 'queued',
  total_bytes INTEGER NOT NULL DEFAULT -1,
  downloaded_bytes INTEGER NOT NULL DEFAULT 0,
  speed INTEGER NOT NULL DEFAULT 0,
  error TEXT NOT NULL DEFAULT '',
  file_deleted INTEGER NOT NULL DEFAULT 0,
  created_at TEXT NOT NULL DEFAULT '',
  updated_at TEXT NOT NULL DEFAULT '',
  finished_at TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS download_settings (
  key TEXT PRIMARY KEY,
  value TEXT NOT NULL DEFAULT ''
);
)SQL";

/// 当前时间（本地时区，秒级）。
std::string nowText() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
    return std::string(buf);
}

// 一行 → 结构体（stmt 已定位到当前行）。
DownloadRow rowFrom(sqlite3_stmt* st) {
    DownloadRow r;
    r.id = sqlite3_column_int64(st, 0);
    r.url = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
    r.fileName = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
    r.filePath = reinterpret_cast<const char*>(sqlite3_column_text(st, 3));
    r.dirPath = reinterpret_cast<const char*>(sqlite3_column_text(st, 4));
    r.tag = reinterpret_cast<const char*>(sqlite3_column_text(st, 5));
    r.state = reinterpret_cast<const char*>(sqlite3_column_text(st, 6));
    r.totalBytes = sqlite3_column_int64(st, 7);
    r.downloadedBytes = sqlite3_column_int64(st, 8);
    r.speed = sqlite3_column_int64(st, 9);
    r.error = reinterpret_cast<const char*>(sqlite3_column_text(st, 10));
    r.fileDeleted = sqlite3_column_int(st, 11);
    r.createdAt = reinterpret_cast<const char*>(sqlite3_column_text(st, 12));
    r.updatedAt = reinterpret_cast<const char*>(sqlite3_column_text(st, 13));
    r.finishedAt = reinterpret_cast<const char*>(sqlite3_column_text(st, 14));
    return r;
}

const char* kSelectCols =
    "id,url,file_name,file_path,dir_path,tag,state,total_bytes,"
    "downloaded_bytes,speed,error,file_deleted,created_at,updated_at,finished_at";

}  // namespace

DownloadDb::~DownloadDb() { close(); }

bool DownloadDb::isOpen() const { return db_ != nullptr; }

void DownloadDb::close() {
    if (db_) { sqlite3_close(db_); db_ = nullptr; }
}

bool DownloadDb::exec(const std::string& sql, std::string* err) {
    char* msg = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
        if (err) *err = msg ? msg : "SQL 执行失败";
        if (msg) sqlite3_free(msg);
        return false;
    }
    return true;
}

bool DownloadDb::open(const std::string& path, std::string* err) {
    close();
    const int rc = sqlite3_open_v2(path.c_str(), &db_,
                                    SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                                    nullptr);
    if (rc != SQLITE_OK) {
        if (err) *err = db_ ? sqlite3_errmsg(db_) : "无法打开下载库";
        close();
        return false;
    }
    sqlite3_busy_timeout(db_, 3000);
    if (!exec(kSchemaSql, err)) { close(); return false; }
    return true;
}

long long DownloadDb::insert(const DownloadRow& row, std::string* err) {
    const char* sql =
        "INSERT INTO download_items(url,file_name,file_path,dir_path,tag,state,total_bytes,"
        "downloaded_bytes,speed,error,created_at,updated_at,finished_at) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return 0;
    }
    const std::string ts = nowText();
    sqlite3_bind_text(st, 1, row.url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, row.fileName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, row.filePath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, row.dirPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, row.tag.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, row.state.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 7, row.totalBytes);
    sqlite3_bind_int64(st, 8, row.downloadedBytes);
    sqlite3_bind_int64(st, 9, row.speed);
    sqlite3_bind_text(st, 10, row.error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 11, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 12, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 13, row.finishedAt.c_str(), -1, SQLITE_TRANSIENT);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return 0;
    }
    return sqlite3_last_insert_rowid(db_);
}

bool DownloadDb::updateProgress(long long id, long long total, long long done, long long speed,
                                 const std::string& state, const std::string& error, std::string* err) {
    const char* sql =
        "UPDATE download_items SET total_bytes=?,downloaded_bytes=?,speed=?,state=?,error=?,"
        "updated_at=?,finished_at=CASE WHEN ? IN ('completed','failed') THEN ? ELSE finished_at END "
        "WHERE id=?";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    const std::string ts = nowText();
    sqlite3_bind_int64(st, 1, total);
    sqlite3_bind_int64(st, 2, done);
    sqlite3_bind_int64(st, 3, speed);
    sqlite3_bind_text(st, 4, state.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 7, state.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 8, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 9, id);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadDb::updateState(long long id, const std::string& state, const std::string& error,
                              std::string* err) {
    const char* sql =
        "UPDATE download_items SET state=?,error=?,updated_at=?,"
        "finished_at=CASE WHEN ? IN ('completed','failed') THEN ? ELSE finished_at END WHERE id=?";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    const std::string ts = nowText();
    sqlite3_bind_text(st, 1, state.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, state.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 6, id);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadDb::updatePaths(long long id, const std::string& dirPath, const std::string& filePath,
                             std::string* err) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE download_items SET dir_path=?,file_path=? WHERE id=?",
                           -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(st, 1, dirPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, filePath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, id);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadDb::updateTrashed(long long id, bool fileDeleted, std::string* err) {
    sqlite3_stmt* st = nullptr;
    const char* sql = "UPDATE download_items SET state='trashed',file_deleted=?,updated_at=? WHERE id=?";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    const std::string ts = nowText();
    sqlite3_bind_int(st, 1, fileDeleted ? 1 : 0);
    sqlite3_bind_text(st, 2, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, id);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadDb::remove(long long id, std::string* err) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM download_items WHERE id=?", -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(st, 1, id);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadDb::clearTrash(std::vector<long long>* removedIds, std::string* err) {
    std::vector<long long> ids;
    {
        std::string e;
        const std::vector<DownloadRow> rows = list("trashed", &e);
        for (const auto& r : rows) ids.push_back(r.id);
    }
    for (long long id : ids) {
        std::string e;
        if (!remove(id, &e)) {
            if (err) *err = e;
            return false;
        }
    }
    if (removedIds) *removedIds = ids;
    return true;
}

std::vector<DownloadRow> DownloadDb::list(const std::string& state, std::string* err) {
    std::vector<DownloadRow> out;
    std::string sql = std::string("SELECT ") + kSelectCols + " FROM download_items";
    if (!state.empty()) sql += " WHERE state=?";
    sql += " ORDER BY id DESC";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return out;
    }
    if (!state.empty()) sqlite3_bind_text(st, 1, state.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(rowFrom(st));
    sqlite3_finalize(st);
    return out;
}

DownloadRow DownloadDb::get(long long id, std::string* err) {
    DownloadRow out;
    std::string sql = std::string("SELECT ") + kSelectCols + " FROM download_items WHERE id=?";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return out;
    }
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW) out = rowFrom(st);
    sqlite3_finalize(st);
    return out;
}

int DownloadDb::getSettingInt(const std::string& key, int dflt) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM download_settings WHERE key=?", -1, &st, nullptr)
        != SQLITE_OK) {
        return dflt;
    }
    sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    int out = dflt;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* v = sqlite3_column_text(st, 0);
        if (v && *v) out = std::atoi(reinterpret_cast<const char*>(v));
    }
    sqlite3_finalize(st);
    return out;
}

bool DownloadDb::setSetting(const std::string& key, const std::string& value, std::string* err) {
    sqlite3_stmt* st = nullptr;
    const char* sql = "INSERT INTO download_settings(key,value) VALUES(?,?) "
                      "ON CONFLICT(key) DO UPDATE SET value=excluded.value";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

namespace {

/// 重试计数的设置键（按下载项 id 存一条）。
std::string retryKey(long long id) { return "retry:" + std::to_string(id); }

}  // namespace

int DownloadDb::getRetryCount(long long id) {
    return getSettingInt(retryKey(id), 0);
}

int DownloadDb::bumpRetryCount(long long id) {
    const int next = getRetryCount(id) + 1;
    std::string err;
    setSetting(retryKey(id), std::to_string(next), &err);
    return next;
}

void DownloadDb::clearRetryCount(long long id) {
    std::string err;
    setSetting(retryKey(id), "0", &err);
}

}  // namespace agent::download::manager
