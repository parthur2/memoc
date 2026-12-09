// storage/db/batch/batch_writer.h —— 单写者批量异步写线程（Db 内部成员）
// 启动后队列空写：批量收集（120ms 窗口 / 200 行/批），队满按优先级丢。
#pragma once

#include <atomic>
#include <string>

#include "storage/db/db_types.h"

namespace agent::storage::db {

class Db;

// 后台批量写线程：循环 enqueue → flush（事务批量事务）。
class BatchWriter {
public:
    explicit BatchWriter(Db& db) : db_(db) {}
    ~BatchWriter() { stop(); }
    BatchWriter(const BatchWriter&) = delete;
    BatchWriter& operator=(const BatchWriter&) = delete;

    bool start(std::string* err);
    void stop();
    void enqueue(SqlOp op);
    bool flush(int timeout_ms = 3000);
    bool started() const { return started_.load(); }
    bool queueEmpty() const;

    struct Stats {
        unsigned long long queued = 0, written = 0, dropped = 0, retried = 0, pendinged = 0;
    };
    Stats stats() const;
    unsigned long long pendinged() const { return pendinged_.load(); }

private:
    Db& db_;
    std::atomic<bool> started_{false};
    std::atomic<unsigned long long> queued_{0};
    std::atomic<unsigned long long> written_{0};
    std::atomic<unsigned long long> dropped_{0};
    std::atomic<unsigned long long> retried_{0};
    std::atomic<unsigned long long> pendinged_{0};
};

}  // namespace agent::storage::db