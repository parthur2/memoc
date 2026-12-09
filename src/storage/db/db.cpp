// storage/db/db.cpp —— Db 类核心：open/close/isPath/DbImpl/ReaderPool/RAII
#include "storage/db/db.h"

#include <chrono>
#include <deque>
#include <thread>
#include <unordered_set>

#include "storage/db/batch/batch_writer.h"
#include "storage/db/infra/exec.h"
#include "storage/db/infra/infra.h"
#include "storage/db/infra/stmt.h"

namespace agent::storage::db {

namespace {

constexpr int kBusyTimeoutMs = 5000;

// 一次性 pragma：busy_timeout 必须第一条。
bool runPragmas(sqlite3* db, bool is_project_db, std::string* err) {
    using namespace infra;
    char* e = nullptr;
    auto exec = [&](const char* sql) {
        int rc = sqlite3_exec(db, sql, nullptr, nullptr, &e);
        if (rc != SQLITE_OK) {
            if (err) *err = e ? e : errOf(db, sql);
            if (e) { sqlite3_free(e); e = nullptr; }
            return false;
        }
        if (e) { sqlite3_free(e); e = nullptr; }
        return true;
    };
    if (!exec("PRAGMA busy_timeout = 5000;")) return false;
    // vendor sqlite3 amalgamation 硬编码 SQLITE_LIMIT_VARIABLE_NUMBER=32766，
    // 超过则分批（Db::insert 内已分批）；SQL_LENGTH 调大避免大批 INSERT 被截。
    sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, 32766);
    sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 10000000);
    if (is_project_db && !exec("PRAGMA auto_vacuum = INCREMENTAL;")) return false;
    const char* ps[] = {
        "PRAGMA journal_mode = WAL;",
        "PRAGMA synchronous = NORMAL;",
        "PRAGMA foreign_keys = ON;",
        "PRAGMA temp_store = MEMORY;",
        "PRAGMA cache_size = -8000;",
    };
    for (const char* p : ps) if (!exec(p)) return false;
    return true;
}

bool isTransient(sqlite3* db) {
    if (!db) return false;
    int rc = sqlite3_errcode(db) & 0xFF;
    return rc == SQLITE_READONLY || rc == SQLITE_BUSY || rc == SQLITE_LOCKED;
}

}  // namespace

// Db 私有实现：读池 + 活动读者计数。
struct DbImpl {
    std::deque<sqlite3*> pool;
    std::unordered_set<sqlite3*> active;
    std::mutex pool_mtx;
    int pool_max = 0;
};

// ---- Db 析构 ----
Db::~Db() {
    close();
    delete impl_;
    impl_ = nullptr;
}

// ---- Db::open ----
bool Db::open(const std::string& path, bool is_project_db, const DbConfig& cfg, std::string* err) {
    using namespace infra;
    std::lock_guard<std::mutex> lk(wmtx_);
    path_ = path;
    is_project_ = is_project_db;
    cfg_ = cfg;

    constexpr int kAttempts = 4;
    const int kBackoffMs[] = {20, 60, 180};
    sqlite3* db = nullptr;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        int rc = sqlite3_open_v2(path.c_str(), &db,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        if (rc != SQLITE_OK) {
            if (err) *err = errOf(db, ("open " + path).c_str());
            if (db) sqlite3_close(db);
            db = nullptr;
            if (attempt + 1 < kAttempts) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kBackoffMs[attempt]));
                continue;
            }
            return false;
        }
        if (!runPragmas(db, is_project_db, err)) {
            sqlite3_close(db); db = nullptr;
            if (attempt + 1 < kAttempts) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kBackoffMs[attempt]));
                continue;
            }
            return false;
        }
        break;
    }
    wdb_ = db;
    ++gen_;

    if (!impl_) {
        impl_ = new DbImpl();
        impl_->pool_max = cfg.reader_pool_max;
    }
    if (!bw_) {
        bw_ = std::make_unique<BatchWriter>(*this);
        std::string berr;
        bw_->start(&berr);
    }
    return true;
}

// ---- Db::close ----
void Db::close() {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (bw_) { bw_->stop(); bw_.reset(); }
    if (impl_) {
        std::lock_guard<std::mutex> pl(impl_->pool_mtx);
        for (sqlite3* c : impl_->pool) {
            sqlite3_wal_checkpoint_v2(c, nullptr, SQLITE_CHECKPOINT_PASSIVE, nullptr, nullptr);
            sqlite3_close_v2(c);
        }
        for (sqlite3* c : impl_->active) {
            sqlite3_wal_checkpoint_v2(c, nullptr, SQLITE_CHECKPOINT_PASSIVE, nullptr, nullptr);
            sqlite3_close_v2(c);
        }
        impl_->pool.clear();
        impl_->active.clear();
    }
    if (wdb_) {
        sqlite3_wal_checkpoint_v2(wdb_, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
        sqlite3_close_v2(wdb_);
        wdb_ = nullptr;
        ++gen_;
    }
}

bool Db::isOpen() const {
    std::lock_guard<std::mutex> lk(wmtx_);
    return wdb_ != nullptr;
}

// ---- Db::lease (RAII 借读连接) ----
Reader Db::lease() const {
    Db* self = const_cast<Db*>(this);
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->pool_mtx);
        if (!impl_->pool.empty()) {
            sqlite3* raw = impl_->pool.front();
            impl_->pool.pop_front();
            impl_->active.insert(raw);
            return Reader(self, raw);
        }
    }
    sqlite3* raw = nullptr;
    std::string path = path_;
    sqlite3_open_v2(path.c_str(), &raw, SQLITE_OPEN_READWRITE, nullptr);
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->pool_mtx);
        if (raw) impl_->active.insert(raw);
    }
    return Reader(self, raw);
}

void Db::releaseReaderImpl(DbImpl* impl, sqlite3* raw) {
    if (!impl || !raw) return;
    std::lock_guard<std::mutex> lk(impl->pool_mtx);
    impl->active.erase(raw);
    if ((int)impl->pool.size() < impl->pool_max) {
        impl->pool.push_back(raw);
    } else {
        sqlite3_close_v2(raw);
    }
}

bool Db::ensureWriteConnLocked(std::string* err) {
    if (wdb_) return true;
    if (err) *err = "ensureWriteConn: write connection is null";
    return false;
}

// ---- Db 内部访问器（BatchWriter friend） ----
sqlite3*  Db::wconn() { return wdb_; }
std::mutex& Db::wmutex() { return wmtx_; }

// ---- Db::stats ----
Db::Stats Db::stats() const {
    Stats s;
    if (bw_) {
        auto bs = bw_->stats();
        s.queued = bs.queued;
        s.written = bs.written;
        s.dropped = bs.dropped;
        s.retried = bs.retried;
        s.pendinged = bs.pendinged;
    }
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->pool_mtx);
        s.readers_active = (int)impl_->active.size();
    }
    return s;
}

bool Db::checkpointTruncate() {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!wdb_) return false;
    return sqlite3_wal_checkpoint_v2(wdb_, nullptr, SQLITE_CHECKPOINT_TRUNCATE,
                                     nullptr, nullptr) == SQLITE_OK;
}

}  // namespace agent::storage::db