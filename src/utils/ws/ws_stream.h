// ws_stream.h —— per-sid 事件环形缓冲（WS 断线续传的核心）
// 语义：每个 sid 一条独立事件流，seq 从 1 起单调递增；容量满时淘汰最旧的。
#pragma once

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace midware {
namespace ws {

// 缓冲里的一条事件
struct FrameItem {
    long long seq = 0;
    std::string payload;
};

// resume 的结果
struct ResumeResult {
    std::vector<FrameItem> frames;  // seq > sinceSeq 的帧，按 seq 升序
    long long droppedBefore = 0;    // 缺口起点 seq（客户端会缺事件）；没有缺口 = 0
};

// 裁决补发起点：want = 客户端要的起点（调用方已按当前轮起点裁剪）；first = 缓冲里实际还剩的最早 seq（0 = 缓冲空）。
// 返回客户端 resuming 后应落的游标：缓冲接得上就原样返回 want，否则抬到 first-1（下一帧正好是 first，连续）。
// 🔴 不做这一步 ⇒ 缓冲淘汰后补发帧与客户端游标永远差一格 ⇒ 客户端反复判 gap ⇒ 补发自激死循环。
long long ResumeStartSeq(long long want, long long first);

// 某 sid 的流快照（hello 帧用）
struct StreamSnapshot {
    long long last = 0;    // 最后一条事件的 seq
    long long round = 0;   // 当前轮起点 seq（上一条 finish 的 seq；0 = 还没结束过一轮）
};

class StreamBuffer {
public:
    StreamBuffer();

    // 设置容量上限（默认 2000 条 / 2MB）
    // 只改上限：存量缓冲在下次 publish 时才被裁剪；maxFrames 至少按 1 生效（保证最新一条必达）
    void configure(size_t maxFrames, size_t maxBytes);

    // 追加一条事件，返回分配的 seq（每个 sid 从 1 起各自计数）
    // 永不阻塞、永不失败：超限时淘汰最旧的一条
    long long publish(const std::string& sid, const std::string& payload);

    // 取 seq > sinceSeq 的帧（按 seq 升序）
    // 返回 false = 该 sid 没有任何缓冲记录（从未 publish 过）；此时 out 为空
    bool resume(const std::string& sid, long long sinceSeq, ResumeResult& out);

    // 缓冲里最早/最晚的 seq；缓冲为空或 sid 未知返回 0
    long long firstSeq(const std::string& sid) const;
    long long lastSeq(const std::string& sid) const;

    // 因容量淘汰而丢掉的条数（诊断用）
    long long droppedCount(const std::string& sid) const;

    // 清掉某 sid 的缓冲内容（会话结束时用）
    // 不重置 seq 计数器 ⇒ 同一 sid 的 seq 全程单调递增
    void clear(const std::string& sid);

    // 当前轮的起点 seq（= 上一条 finish 事件的 seq；0 = 该 sid 还没结束过一轮）。
    // 🔴 续传**只补发当前轮**的事件 ⇒ 客户端接管时拿到的是本轮正文，
    //    不会被更早轮次的 finish 误判成「本轮已收口」（页面刷新后的接管靠这条）。
    long long roundBase(const std::string& sid) const;

    // 所有「还有可续传内容」的 sid → 流快照。
    // 🔴 只含 items 非空的 sid：会话销毁时 clear 过 / 从没 publish 过 ⇒ 不出现
    //    ⇒ 客户端按这份清单自动订阅时，不会订阅一堆已结束的会话。
    // 用途：WS 握手后推 hello 帧（告知各活跃 sid 的最后 seq 与当前轮起点）。
    std::unordered_map<std::string, StreamSnapshot> activeSeqSnapshot() const;

private:
    // 每个 sid 一份缓冲
    struct Buf {
        std::deque<FrameItem> items;
        size_t bytes = 0;
        long long nextSeq = 1;
        long long dropped = 0;
        // 当前轮起点 = 上一条 finish 事件的 seq（0 = 还没结束过一轮）
        long long roundSeq = 0;
    };

    // 容量裁剪：超限时淘汰最旧的一条（至少保留最新一条）
    void enforceLimit(Buf& b);

    mutable std::mutex mu_;
    std::unordered_map<std::string, Buf> bufs_;
    size_t maxFrames_ = 2000;
    size_t maxBytes_ = 2u * 1024u * 1024u;
};

}  // namespace ws
}  // namespace midware
