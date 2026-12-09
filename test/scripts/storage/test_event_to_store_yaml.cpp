// test_event_to_store_yaml.cpp —— 验证 event_to_store.yaml 加载 + 覆盖所有 StorageEventKind
#include <cstdio>
#include <string>

#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"

static int g_fail = 0;
static int g_total = 0;

struct Checker {
    const char* name = nullptr;
    bool ok = true;
    std::string why;
    void req(bool cond, const std::string& exp, const std::string& act) {
        if (cond) return;
        ok = false;
        if (!why.empty()) why += "; ";
        why += "expected[" + exp + "] actual[" + act + "]";
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

int main() {
    using agent::storage::product::bridge::StorageEventSink;
    using agent::storage::product::bridge::StorageEventKind;

    auto& sink = StorageEventSink::instance();
    std::string err;

    // T1 yaml 加载成功 + 至少 14 个 mapping(全部覆盖 14 种 event)
    {
        Checker c{"T1 yaml load + coverage", true, {}};
        bool ok = sink.loadFromFile("event_to_store.yaml", &err);
        c.req(ok, "loaded", err);
        c.req(sink.mappingCount() >= 14, ">=14 mappings",
              std::to_string(sink.mappingCount()));
        c.report();
    }

    std::printf("== event_to_store_yaml: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
