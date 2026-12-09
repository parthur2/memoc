// test_db_manager_concurrent.cpp —— DbManager LRU race 回归测试
// 验证:多线程并发调 DbManager::project(pid) 不再触发 STATUS_STACK_BUFFER_OVERRUN(cache_mu_ 保护 dbs_/lru_)
// 场景:预建 16 个 project 触发 LRU 淘汰 → 8 worker × 200 次命中 cache + 8 worker × 100 次随机 pid 淘汰 → close 干净
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"

namespace fs = std::filesystem;

static int g_fail = 0;
static std::atomic<int> g_caught{0};
static std::atomic<int> g_ok{0};

// 让 cache_max 很小,频繁淘汰。
static void setSmallCfg() {
    agent::storage::db::DbConfig cfg;
    cfg.project_cache_max = 4;
    cfg.busy_timeout_ms = 1000;
    cfg.batch_queue_max = 100;
    cfg.batch_max_rows = 50;
    cfg.batch_window_ms = 50;
    agent::storage::db::DbManager::instance().updateConfig(cfg);
}

using agent::storage::Storage;

// 阶段 A:8 worker × 200 次 project(pid),命中 cache(锁竞争 + LRU 重排)
static void test_stage_a_cache_hit() {
    std::printf("  阶段 A:8 worker × 200 次 project(pid) — 命中 cache\n");
    {
        std::vector<std::thread> ts;
        std::atomic<int> err_a{0};
        for (int t = 0; t < 8; ++t) {
            ts.emplace_back([t, &err_a] {
                for (int i = 0; i < 200; ++i) {
                    long long pid = 100 + (t + i) % 16;
                    try {
                        auto& db = agent::storage::db::DbManager::instance().project(pid);
                        (void)db.isOpen();
                        g_ok.fetch_add(1);
                    } catch (...) { err_a.fetch_add(1); ++g_caught; }
                }
            });
        }
        for (auto& th : ts) th.join();
        if (err_a.load() != 0) {
            std::printf("FAIL 阶段 A: %d 异常\n", err_a.load());
            ++g_fail;
        } else {
            std::printf("PASS 阶段 A:1600 calls OK\n");
        }
    }
}
// 阶段 B:8 worker × 100 次 project(随机 pid) — 频繁淘汰
static void test_stage_b_lru_evict() {
    std::printf("  阶段 B:8 worker × 100 次 project(pid) — 频繁 LRU 淘汰\n");
    {
        std::mt19937 rng(42);
        std::vector<std::thread> ts;
        std::atomic<int> err_b{0};
        for (int t = 0; t < 8; ++t) {
            ts.emplace_back([t, &rng, &err_b] {
                std::mt19937 r = rng;
                r.seed(42 + t);
                for (int i = 0; i < 100; ++i) {
                    long long pid = 100 + (int)(r() % 16);
                    try {
                        auto& db = agent::storage::db::DbManager::instance().project(pid);
                        (void)db.isOpen();
                        g_ok.fetch_add(1);
                    } catch (...) { err_b.fetch_add(1); ++g_caught; }
                }
            });
        }
        for (auto& th : ts) th.join();
        if (err_b.load() != 0) {
            std::printf("FAIL 阶段 B: %d 异常\n", err_b.load());
            ++g_fail;
        } else {
            std::printf("PASS 阶段 B:800 calls OK\n");
        }
    }
}
// 阶段 C:验证 shutdown 干净(若 race 未修,这里会崩)
static void test_stage_c_clean_close(Storage& st) {
    std::printf("  阶段 C:Storage::close() 干净退出\n");
    try {
        st.close();
        std::printf("PASS Storage::close clean\n");
    } catch (const std::exception& e) {
        std::printf("FAIL Storage::close threw: %s\n", e.what());
        ++g_fail;
    }
}
// 库路径在 build/release/cmake/Release;runtime mtime 检查由 test_memoc.ps1 完成。
int main() {
    std::printf("== test_db_manager_concurrent (DbManager LRU race) ==\n");

    const std::string root = std::string("test/scripts/storage/_run/db_mgr_race");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    auto& st = agent::storage::Storage::instance();
    std::string oe;
    if (!st.open(root, &oe)) {
        std::printf("FAIL Storage::open: %s\n", oe.c_str());
        return 1;
    }
    setSmallCfg();

    // 预建 16 个 project + 各自目录 + 空 project.db(让 project(pid) 走 cache miss → 创建 → 入 cache → 后续命中)
    std::vector<long long> pids;
    {
        std::string err;
        for (int i = 0; i < 16; ++i) {
            std::string proj_dir = root + "/1/" + std::to_string(100 + i);
            fs::create_directories(proj_dir, ec);
            // 在该目录下放一个空 .db 文件让 Db::open 拿到(SQLITE_OPEN_CREATE 会创建文件,但目录必须存在)
            long long pid = st.projects().ensureProject(1, proj_dir, "p" + std::to_string(i), &err);
            if (pid <= 0) {
                std::printf("FAIL ensureProject[%d]: %s\n", i, err.c_str());
                return 1;
            }
            pids.push_back(pid);
        }
    }
    test_stage_a_cache_hit();
    test_stage_b_lru_evict();
    test_stage_c_clean_close(st);

    std::printf("  累计:成功 %d / 异常 %d\n", g_ok.load(), g_caught.load());
    std::printf("== db_manager_concurrent: %d failure(s) ==\n", g_fail);
    return g_fail;
}
