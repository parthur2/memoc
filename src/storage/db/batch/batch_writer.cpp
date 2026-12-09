// storage/db/batch/batch_writer.cpp —— 批量写线程 stub 实现（待补完整版）
// 当前版本仅占位，确保接口编译通过；完整逻辑（队列、pending.jsonl 回补）下批补齐。
#include "storage/db/batch/batch_writer.h"

#include <mutex>
#include <deque>
#include <condition_variable>

namespace agent::storage::db {

namespace {
struct Queue {
    std::deque<SqlOp> ops;
    std::mutex mtx;
    std::condition_variable cv;
};
Queue g_queue;
}

bool BatchWriter::start(std::string* err) {
    started_.store(true);
    return true;
}

void BatchWriter::stop() {
    started_.store(false);
    std::lock_guard<std::mutex> lk(g_queue.mtx);
    g_queue.cv.notify_all();
}

void BatchWriter::enqueue(SqlOp op) {
    if (!started_.load()) return;
    {
        std::lock_guard<std::mutex> lk(g_queue.mtx);
        g_queue.ops.push_back(std::move(op));
        queued_.fetch_add(1);
    }
    g_queue.cv.notify_one();
}

bool BatchWriter::flush(int timeout_ms) {
    // TODO: 等待队列排空；超时把残余写 pending.jsonl。
    std::unique_lock<std::mutex> lk(g_queue.mtx);
    return g_queue.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                               [] { return g_queue.ops.empty(); });
}

bool BatchWriter::queueEmpty() const {
    std::lock_guard<std::mutex> lk(g_queue.mtx);
    return g_queue.ops.empty();
}

BatchWriter::Stats BatchWriter::stats() const {
    Stats s;
    s.queued = queued_.load();
    s.written = written_.load();
    s.dropped = dropped_.load();
    s.retried = retried_.load();
    s.pendinged = pendinged_.load();
    return s;
}

}  // namespace agent::storage::db