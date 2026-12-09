// ws_stream_test —— per-sid 事件环形缓冲的独立验证（2026-10-24）。
// 覆盖：seq 从 1 单调递增 / 容量淘汰（条数与字节两维）/ resume 精确补发 / 缺口判定（droppedBefore = since+1）/
//       多 sid 隔离 / 并发 publish 不崩且 seq 不重复。
#include "ws_stream.h"

#include <cstdio>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s%s%s\n", name, detail.empty() ? "" : " - ", detail.c_str());
    }
}

using midware::ws::ResumeResult;
using midware::ws::StreamBuffer;

void testSeqMonotonic() {
    StreamBuffer buf;
    check("seq/第一条事件 seq=1", buf.publish("s1", "a") == 1);
    check("seq/第二条事件 seq=2", buf.publish("s1", "b") == 2);
    check("seq/第三条事件 seq=3", buf.publish("s1", "c") == 3);
    check("seq/firstSeq=1", buf.firstSeq("s1") == 1);
    check("seq/lastSeq=3", buf.lastSeq("s1") == 3);
    check("seq/未知 sid 的 firstSeq/lastSeq 都是 0",
          buf.firstSeq("nope") == 0 && buf.lastSeq("nope") == 0);
}

void testEvictByCount() {
    StreamBuffer buf;
    buf.configure(3, 1024 * 1024);
    for (int i = 0; i < 5; ++i) buf.publish("s", "x");
    check("淘汰/条数超限后只留最新 3 条", buf.firstSeq("s") == 3 && buf.lastSeq("s") == 5);
    check("淘汰/淘汰计数=2", buf.droppedCount("s") == 2);

    ResumeResult r;
    buf.resume("s", 0, r);
    check("淘汰/resume 拿到 3 帧且 seq 升序",
          r.frames.size() == 3 && r.frames[0].seq == 3 && r.frames[1].seq == 4 &&
              r.frames[2].seq == 5);
    check("淘汰/缺口判定：since=0 ⇒ droppedBefore=1（缺口起点）", r.droppedBefore == 1);
}

void testEvictByBytes() {
    StreamBuffer buf;
    buf.configure(1000, 10);
    buf.publish("s", "12345");
    buf.publish("s", "12345");
    check("淘汰/字节未超限时不淘汰", buf.firstSeq("s") == 1 && buf.lastSeq("s") == 2);
    buf.publish("s", "12345");
    check("淘汰/字节超限淘汰最旧的一条",
          buf.firstSeq("s") == 2 && buf.lastSeq("s") == 3 && buf.droppedCount("s") == 1);
}

void testResume() {
    StreamBuffer buf;
    for (int i = 0; i < 5; ++i) buf.publish("s", "v" + std::to_string(i));

    ResumeResult r;
    check("resume/since=2 ⇒ 补发 3,4,5",
          buf.resume("s", 2, r) && r.frames.size() == 3 && r.frames[0].seq == 3 &&
              r.frames[2].seq == 5);
    check("resume/since=2 无缺口", r.droppedBefore == 0);

    buf.resume("s", 5, r);
    check("resume/since=5 ⇒ 没有新帧", r.frames.empty() && r.droppedBefore == 0);

    buf.resume("s", 0, r);
    check("resume/since=0 ⇒ 全量 5 帧且无缺口",
          r.frames.size() == 5 && r.droppedBefore == 0 && r.frames[0].payload == "v0");

    check("resume/未知 sid 返回 false", !buf.resume("nope", 0, r) && r.frames.empty());
}

void testGap() {
    StreamBuffer buf;
    buf.configure(2, 1024 * 1024);
    for (int i = 0; i < 5; ++i) buf.publish("s", "x");

    ResumeResult r;
    buf.resume("s", 2, r);
    check("缺口/since=2 ⇒ droppedBefore=3（缺口起点 = since+1）", r.droppedBefore == 3);
    check("缺口/since=2 ⇒ 仍补发 4,5", r.frames.size() == 2 && r.frames[0].seq == 4);

    buf.resume("s", 3, r);
    check("缺口/since=3 紧贴最早 seq ⇒ 无缺口", r.droppedBefore == 0);

    buf.resume("s", 0, r);
    check("缺口/since=0 ⇒ droppedBefore=1", r.droppedBefore == 1);
}

void testSidIsolation() {
    StreamBuffer buf;
    buf.publish("A", "a1");
    buf.publish("A", "a2");
    buf.publish("B", "b1");
    check("隔离/各 sid 的 seq 各自从 1 开始",
          buf.firstSeq("A") == 1 && buf.lastSeq("A") == 2 && buf.firstSeq("B") == 1 &&
              buf.lastSeq("B") == 1);

    ResumeResult ra, rb;
    buf.resume("A", 0, ra);
    buf.resume("B", 0, rb);
    check("隔离/A 的内容不串到 B",
          ra.frames.size() == 2 && ra.frames[0].payload == "a1" && rb.frames.size() == 1 &&
              rb.frames[0].payload == "b1");

    buf.clear("A");
    check("隔离/clear A 不影响 B", buf.firstSeq("A") == 0 && buf.lastSeq("B") == 1);
}

void testRoundBase() {
    StreamBuffer buf;
    buf.publish("s", "{\"t\":\"content\",\"text\":\"a\"}");
    buf.publish("s", "{\"t\":\"content\",\"text\":\"b\"}");
    check("轮次/还没收口时 roundBase=0", buf.roundBase("s") == 0);
    buf.publish("s", "{\"t\":\"finish\",\"ok\":true}");
    check("轮次/finish 之后 roundBase = 该 finish 的 seq", buf.roundBase("s") == 3);
    buf.publish("s", "{\"t\":\"content\",\"text\":\"c\"}");
    check("轮次/新一轮的事件不改变 roundBase", buf.roundBase("s") == 3);
    buf.publish("s", "{\"t\":\"finish\",\"ok\":true}");
    check("轮次/第二轮收口后 roundBase 前移", buf.roundBase("s") == 5);
    check("轮次/未知 sid 的 roundBase=0", buf.roundBase("nope") == 0);
}

void testRoundDetectOnlyFinish() {
    StreamBuffer buf;
    // 正文里带 "finish" 字样但事件类型不是 finish ⇒ 不该被当成轮次收口。
    buf.publish("s", "{\"t\":\"content\",\"text\":\"the finish line\"}");
    check("轮次/非 finish 事件不推进 roundBase", buf.roundBase("s") == 0);
    buf.publish("s", "{\"t\":\"log\",\"text\":\"finish\"}");
    check("轮次/log 事件里的 finish 字样不算收口", buf.roundBase("s") == 0);
}

void testActiveSnapshot() {
    StreamBuffer buf;
    buf.publish("A", "{\"t\":\"content\"}");
    buf.publish("A", "{\"t\":\"finish\"}");
    buf.publish("A", "{\"t\":\"content\"}");
    buf.publish("B", "{\"t\":\"content\"}");
    const auto snap = buf.activeSeqSnapshot();
    check("快照/两个活跃 sid 都在清单里", snap.size() == 2);
    auto it = snap.find("A");
    check("快照/last = 最后一条事件的 seq", it != snap.end() && it->second.last == 3);
    check("快照/round = 当前轮起点（上一条 finish 的 seq）", it != snap.end() && it->second.round == 2);
    auto itb = snap.find("B");
    check("快照/没结束过的 sid round=0", itb != snap.end() && itb->second.round == 0);
    buf.clear("A");
    check("快照/clear 过的 sid 不进清单", buf.activeSeqSnapshot().count("A") == 0);
    check("快照/clear 后 roundBase 归零", buf.roundBase("A") == 0);
}

void testClearKeepsSeqMonotonic() {
    StreamBuffer buf;
    buf.publish("s", "x");
    buf.publish("s", "y");
    buf.clear("s");
    check("clear/清空后缓冲为空", buf.firstSeq("s") == 0 && buf.lastSeq("s") == 0);
    check("clear/seq 计数器不重置（保持单调）", buf.publish("s", "z") == 3);
    check("clear/淘汰计数清零", buf.droppedCount("s") == 0);
}

void testConcurrentPublish() {
    StreamBuffer buf;
    const int kThreads = 4;
    const int kPer = 250;
    std::vector<std::vector<long long>> got(kThreads);
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&buf, &got, t]() {
            for (int i = 0; i < kPer; ++i) {
                got[t].push_back(buf.publish("c", "e" + std::to_string(t) + "-" + std::to_string(i)));
            }
        });
    }
    for (auto& w : workers) w.join();

    std::set<long long> all;
    size_t total = 0;
    for (const auto& v : got) {
        total += v.size();
        for (long long s : v) all.insert(s);
    }
    check("并发/发布条数正确", total == (size_t)(kThreads * kPer));
    check("并发/seq 无重复", all.size() == total);
    check("并发/seq 覆盖 1..N", !all.empty() && *all.begin() == 1 &&
                                 *all.rbegin() == (long long)total);

    ResumeResult r;
    buf.resume("c", 0, r);
    check("并发/resume 取回全部且首尾正确",
          r.frames.size() == total && r.frames.front().seq == 1 &&
              r.frames.back().seq == (long long)total);

    bool ascending = true;
    for (size_t i = 1; i < r.frames.size(); ++i) {
        if (r.frames[i].seq != r.frames[i - 1].seq + 1) ascending = false;
    }
    check("并发/resume 序号连续递增", ascending);
}

// 补发起点裁决：缓冲淘汰后客户端游标必须落到「补发首帧的前一位」，否则永远差一格 ⇒ 补发自激。
void testResumeStartSeq() {
    using midware::ws::ResumeStartSeq;
    check("起点/缓冲接得上 ⇒ 原样返回 want", ResumeStartSeq(10, 11) == 10);
    check("起点/缓冲缺了 want 之后的帧 ⇒ 抬到 first-1", ResumeStartSeq(1211, 30252) == 30251);
    check("起点/缓冲为空 ⇒ 原样返回 want", ResumeStartSeq(1211, 0) == 1211);
    check("起点/客户端游标比缓冲还新 ⇒ 不后退", ResumeStartSeq(5000, 11) == 5000);
    check("起点/want=0 且缓冲从 1 开始 ⇒ 保持 0", ResumeStartSeq(0, 1) == 0);

    StreamBuffer buf;
    buf.configure(3, 1024 * 1024);
    for (int i = 0; i < 6; ++i) buf.publish("s", "p" + std::to_string(i));
    check("起点/淘汰后缓冲最早 seq=4", buf.firstSeq("s") == 4);
    ResumeResult r;
    buf.resume("s", 1, r);
    check("起点/淘汰后 resume 有缺口", r.droppedBefore == 2 && !r.frames.empty());
    const long long from = ResumeStartSeq(1, r.frames.front().seq);
    check("起点/落点 +1 = 补发首帧（连续，不差一格）", from + 1 == r.frames.front().seq);
}

}  // namespace

int main() {
    std::printf("[ws_stream] per-sid 环形缓冲\n");
    testSeqMonotonic();
    testEvictByCount();
    testEvictByBytes();
    testResume();
    testGap();
    testSidIsolation();
    testRoundBase();
    testRoundDetectOnlyFinish();
    testActiveSnapshot();
    testClearKeepsSeqMonotonic();
    testConcurrentPublish();
    testResumeStartSeq();
    std::printf("%s %d passed, %d failed\n", g_fail ? "FAILED" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
