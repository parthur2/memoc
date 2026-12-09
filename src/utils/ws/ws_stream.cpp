// ws_stream.cpp —— per-sid 事件环形缓冲实现
#include "ws_stream.h"

namespace midware {
namespace ws {

namespace {

// 事件载荷是不是「一轮收口」（finish）—— 决定当前轮的起点在哪。
// 🔴 自己解析，不依赖 midware::JsonGet：ws_stream 是最底层的一格
//    （ws_stream_test 只编它一个文件，链不上 midware_util）。
static bool isFinishPayload(const std::string& payload) {
    const std::string key = "\"t\"";
    size_t p = payload.find(key);
    if (p == std::string::npos) return false;
    p += key.size();
    while (p < payload.size() && (payload[p] == ' ' || payload[p] == '\t')) ++p;
    if (p >= payload.size() || payload[p] != ':') return false;
    ++p;
    while (p < payload.size() && (payload[p] == ' ' || payload[p] == '\t')) ++p;
    if (p >= payload.size() || payload[p] != '"') return false;
    ++p;
    return payload.compare(p, 7, "finish\"") == 0;
}

}  // anonymous

StreamBuffer::StreamBuffer() = default;

void StreamBuffer::configure(size_t maxFrames, size_t maxBytes) {
    std::lock_guard<std::mutex> g(mu_);
    maxFrames_ = maxFrames ? maxFrames : 1;
    maxBytes_ = maxBytes ? maxBytes : 1;
}

long long StreamBuffer::publish(const std::string& sid, const std::string& payload) {
    std::lock_guard<std::mutex> g(mu_);
    Buf& b = bufs_[sid];
    FrameItem item;
    item.seq = b.nextSeq++;
    item.payload = payload;
    b.bytes += payload.size();
    b.items.push_back(std::move(item));
    // 一轮收口（finish）⇒ 当前轮起点挪到这条 ⇒ 之后的补发只含「新一轮」的事件。
    if (isFinishPayload(payload)) b.roundSeq = b.items.back().seq;
    enforceLimit(b);
    return b.items.back().seq;
}

bool StreamBuffer::resume(const std::string& sid, long long sinceSeq, ResumeResult& out) {
    std::lock_guard<std::mutex> g(mu_);
    out.frames.clear();
    out.droppedBefore = 0;
    auto it = bufs_.find(sid);
    if (it == bufs_.end()) return false;
    const Buf& b = it->second;
    if (b.items.empty()) return true;
    const long long first = b.items.front().seq;
    if (sinceSeq < first - 1) out.droppedBefore = sinceSeq + 1;
    for (const auto& item : b.items) {
        if (item.seq > sinceSeq) out.frames.push_back(item);
    }
    return true;
}

long long ResumeStartSeq(long long want, long long first) {
    // 缓冲里已经没有 want 之后的帧 ⇒ 起点抬到 first-1，让补发帧与客户端游标接得上。
    if (first > 0 && want < first - 1) return first - 1;
    return want;
}

long long StreamBuffer::firstSeq(const std::string& sid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = bufs_.find(sid);
    if (it == bufs_.end() || it->second.items.empty()) return 0;
    return it->second.items.front().seq;
}

long long StreamBuffer::lastSeq(const std::string& sid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = bufs_.find(sid);
    if (it == bufs_.end() || it->second.items.empty()) return 0;
    return it->second.items.back().seq;
}

long long StreamBuffer::droppedCount(const std::string& sid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = bufs_.find(sid);
    if (it == bufs_.end()) return 0;
    return it->second.dropped;
}

void StreamBuffer::clear(const std::string& sid) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = bufs_.find(sid);
    if (it == bufs_.end()) return;
    it->second.items.clear();
    it->second.bytes = 0;
    it->second.dropped = 0;
    // 当前轮起点一并归零：缓冲已清空 ⇒ 没有「当前轮」可续传。
    it->second.roundSeq = 0;
}

long long StreamBuffer::roundBase(const std::string& sid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = bufs_.find(sid);
    if (it == bufs_.end()) return 0;
    return it->second.roundSeq;
}

std::unordered_map<std::string, StreamSnapshot> StreamBuffer::activeSeqSnapshot() const {
    std::lock_guard<std::mutex> g(mu_);
    std::unordered_map<std::string, StreamSnapshot> out;
    for (const auto& kv : bufs_) {
        // 没内容可续传 ⇒ 不进清单
        if (kv.second.items.empty()) continue;
        StreamSnapshot s;
        s.last = kv.second.items.back().seq;
        s.round = kv.second.roundSeq;
        out.emplace(kv.first, s);
    }
    return out;
}

void StreamBuffer::enforceLimit(Buf& b) {
    while (b.items.size() > 1 &&
           (b.items.size() > maxFrames_ || b.bytes > maxBytes_)) {
        b.bytes -= b.items.front().payload.size();
        b.items.pop_front();
        b.dropped++;
    }
}

}  // namespace ws
}  // namespace midware
