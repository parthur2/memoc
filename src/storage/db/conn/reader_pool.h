// storage/db/conn/reader_pool.h —— 读连接 RAII（Db::lease() 返回，析构自动归还）
// 池满时归还的临时短连接直接关闭；池内长连接保留给下一次 lease。
#pragma once

#include <sqlite3.h>

namespace agent::storage::db {

class Db;
// sqlite3 是 C 全局类型，这里需要让 agent::storage::db 命名空间能找到
using ::sqlite3;

// 借出的读连接句柄（move-only）。pool 内部态由 DbImpl mutex 保护。
class Reader {
public:
    Reader() = default;
    Reader(Reader&& o) noexcept;
    Reader& operator=(Reader&& o) noexcept;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader();

    sqlite3* raw() const { return raw_; }
    // 提前归还（与析构同义）。
    void reset();

private:
    friend class Db;
    Reader(Db* owner, sqlite3* raw) : owner_(owner), raw_(raw) {}
    Db*      owner_ = nullptr;
    sqlite3* raw_   = nullptr;
};

}  // namespace agent::storage::db