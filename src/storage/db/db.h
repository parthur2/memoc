// storage/db/db.h —— Db 单例类：一个 Db 实例 = 一个数据库长连接 + 读写分离
// 构造函数私有；只有 DbManager 能构造。外部必须通过 DbManager::db(name) 拿 Db 引用。
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "storage/db/db_types.h"
#include "storage/db/query_cond.h"
#include "storage/db/conn/reader_pool.h"
#include "storage/db/conn/writer_conn.h"

struct sqlite3;

namespace agent::storage::db {

class BatchWriter;
struct DbConfig {
    int busy_timeout_ms   = 5000;
    int reader_pool_max   = 2;
    int project_cache_max = 8;
    int batch_queue_max   = 5000;
    int batch_max_rows    = 200;
    int batch_window_ms   = 120;
};

// 单库读写分离通道（final 防继承）。
class Db final {
public:
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    Db() = default;  // public for std::unique_ptr<Db> instantiation (DbManager is the canonical constructor)
    ~Db();

    // ====== 基础设施（生命周期） ======
    bool open(const std::string& path, bool is_project_db, const DbConfig& cfg, std::string* err);
    void close();
    bool isOpen() const;
    const std::string& path() const { return path_; }

    // ====== 读：池借长连接（RAII 归还；池空临时短连接） ======
    Reader lease() const;

    // ====== 写三通道（单写连接 + mutex 串行） ======
    bool write(std::function<bool(Writer&)> fn, std::string* err);
    bool withTxn(std::function<bool(sqlite3*)> fn, std::string* err);
    bool maintain(std::function<bool(sqlite3*)> fn, std::string* err);

    // ====== 批量异步写 ======
    void enqueue(SqlOp op);
    bool flush(int timeout_ms = 3000);

    // ====== 业务查询（裸 SQL + Param） ======
    std::vector<RawRow> query(const std::string& sql,
                              const std::vector<Param>& params = {},
                              std::string* err = nullptr);
    std::optional<RawRow> first(const std::string& sql,
                                const std::vector<Param>& params = {},
                                std::string* err = nullptr);
    std::string getScalar(const std::string& field,
                          const std::string& sql,
                          const std::vector<Param>& params = {},
                          std::string* err = nullptr);
    std::vector<std::string> getColumn(const std::string& field,
                                       const std::string& sql,
                                       const std::vector<Param>& params = {},
                                       std::string* err = nullptr);
    int execute(const std::string& sql,
                const std::vector<Param>& params = {},
                std::string* err = nullptr);
    long long lastInsertId();

    // ====== 业务查询（QueryCond → db 拼 SQL） ======
    std::vector<RawRow> query(const QueryCond& cond, std::string* err = nullptr);
    std::optional<RawRow> first(const QueryCond& cond, std::string* err = nullptr);
    long long count(const QueryCond& cond, std::string* err = nullptr);

    // ====== 业务写（InsertSpec / UpdateSpec / DeleteSpec） ======
    long long insert(const InsertSpec& spec, std::string* err = nullptr);
    int execute(const UpdateSpec& spec, std::string* err = nullptr);
    int execute(const DeleteSpec& spec, std::string* err = nullptr);

    // ====== DDL/迁移：跑多语句（仅 product 层 facade 建表用） ======
    bool execMulti(const char* sql, std::string* err = nullptr);

    // ====== 观测 ======
    struct Stats {
        unsigned long long written = 0, queued = 0, dropped = 0, retried = 0, pendinged = 0;
        int readers_active = 0;
    };
    Stats stats() const;
    bool checkpointTruncate();

private:
    friend class DbManager;
    friend class BatchWriter;
    friend class Reader;

    // BatchWriter 专用
    sqlite3*      wconn();
    std::mutex&   wmutex();
    const DbConfig& cfgRef() const { return cfg_; }
    unsigned      wconnGeneration() const { return gen_; }
    bool ensureWriteConnLocked(std::string* err);
    void releaseReaderImpl(struct DbImpl* impl, sqlite3* raw);

    // SQL builder helper（私有，保证 ≤ 50 行）
    std::pair<std::string, std::vector<Param>> buildSqlFromCond_(const QueryCond& cond) const;
    std::pair<std::string, std::vector<Param>> buildInsertSql_(const InsertSpec& spec) const;
    std::pair<std::string, std::vector<Param>> buildUpdateSql_(const UpdateSpec& spec) const;
    std::pair<std::string, std::vector<Param>> buildDeleteSql_(const DeleteSpec& spec) const;

    // 单条查询 → RawRow 列表
    std::vector<RawRow> execQuerySql_(const std::string& sql,
                                      const std::vector<Param>& params,
                                      std::string* err);
    std::optional<RawRow> execFirstSql_(const std::string& sql,
                                         const std::vector<Param>& params,
                                         std::string* err);
    int execChangesSql_(const std::string& sql,
                        const std::vector<Param>& params,
                        std::string* err);

    std::string path_;
    bool        is_project_ = false;
    DbConfig    cfg_;
    mutable std::mutex wmtx_;
    sqlite3*           wdb_ = nullptr;
    unsigned           gen_  = 0;
    mutable struct DbImpl* impl_ = nullptr;
    std::unique_ptr<BatchWriter> bw_;
};

}  // namespace agent::storage::db