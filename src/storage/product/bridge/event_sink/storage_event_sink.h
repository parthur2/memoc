// product/bridge/event_sink/storage_event_sink.h —— StorageEventSink 单例
// 业务事件 → store.method 路由。路由表从 event_to_store.yaml 加载,
// 单一来源 + 数据驱动,不写 if-else 硬编码。
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "storage/product/bridge/event_sink/storage_event.h"

namespace agent::storage::product::bridge {

// 路由表的一行:YAML 解析后的中间表示
struct RouteMapping {
    std::string event;        // StorageEventKind 名称(字符串)
    std::string store;        // 目标 store 名字(round/message/toolcall/...)
    std::string method;       // 目标 store 的方法名
    std::vector<std::string> args;  // 参数路径列表,见 cpp 实现
};

class StorageEventSink {
public:
    static StorageEventSink& instance();

    // 初始化:加载 event_to_store.yaml(从 <exeDir>/.memoc/bridge/event_to_store.yaml)。
    // 若找不到文件或解析失败,mappings_ 为空但 sink 仍可用,事件消费会写 oplog 报警。
    bool init(std::string* err);

    // 消费一个事件:按 mappings_ 路由到对应 store.method。失败时 *err 非空。
    bool consume(const StorageEvent& ev, std::string* err);

    // 测试/调参用:返回当前 mappings 数(0 = 未加载或 yaml 为空)
    size_t mappingCount() const { return mappings_.size(); }

    // 测试用:把 yaml 强制从指定路径加载(覆盖默认搜索路径)
    bool loadFromFile(const std::string& abs_path, std::string* err);

    // ---- 工具调用行索引 ----
    // toolcalls 表没有唯一业务键列(同一轮可多次同名调用)⇒ 用进程内索引把
    // 「报调用」与「报结果」合并到同一行。索引丢了只会退化成两行,不会写串行。
    // 工具调用行:(项目,会话,轮次,消息,调用 id 或工具名) → toolcalls.id
    long long toolRowOf(long long pid, long long conv_id, long long round_id,
                        long long message_id, const std::string& tool_call_id,
                        const std::string& tool_name) const;
    void setToolRow(long long pid, long long conv_id, long long round_id,
                    long long message_id, const std::string& tool_call_id,
                    const std::string& tool_name, long long row_id);

private:
    StorageEventSink() = default;
    StorageEventSink(const StorageEventSink&) = delete;
    StorageEventSink& operator=(const StorageEventSink&) = delete;

    // 内部:解析一段 YAML 文本 → mappings_。空文本不清空现有 mappings。
    bool parseYaml(const std::string& text, std::string* err);

    // ---- 工具调用行索引 ----
    // 记 (项目,会话,轮次,消息,工具调用 id) → 工具调用行号,让"调用落盘"与"结果落盘"合并成一行。
    // 🔴 轮次行**不需要**索引:roundlist 按业务键 (convId, subid, round_no) 直接寻址。
    std::string toolKey(long long pid, long long conv_id, long long round_id,
                        long long message_id, const std::string& tool_call_id,
                        const std::string& tool_name) const;
    // 默认 yaml 搜索路径(顺序):
    //   1) <exeDir>/.memoc/bridge/event_to_store.yaml
    //   2) <storage_root>/.memoc/bridge/event_to_store.yaml
    //   3) <exeDir>/.memoc/agent/event_to_store.yaml  (legacy 兜底)
    std::vector<std::string> candidatePaths() const;

    // 派发单个 mapping 到 store.method;真实映射在 cpp 的 dispatch table 里。
    // 失败写 oplog 报警(用 Storage 的 oplog store),不丢事件。
    bool dispatch(const RouteMapping& m, const StorageEvent& ev, std::string* err);

    bool initialized_ = false;
    std::vector<RouteMapping> mappings_;
    std::unordered_map<std::string, long long> tool_rows_;   // toolKey  → toolcalls.id
};

}  // namespace agent::storage::product::bridge
