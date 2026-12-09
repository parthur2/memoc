// builtin/proc/proc_slot.cpp —— 槽位表 + 输出收集实现（环形保留 / log_file 双写）。
#include "infra/tool/builtin/proc/proc_slot.h"

#include "infra/entity/defaults.h"

#include "support/text_util.h"

#include <deque>
#include <map>

namespace agent::infra::builtin::proc_slot {

namespace {

std::mutex g_map_mu;
std::map<unsigned long, std::shared_ptr<Slot>> g_slots;
std::deque<unsigned long> g_order;        // 插入顺序（旧的在前）
constexpr size_t kKeepSlots = 64;          // 槽位表最多保留多少个（含已退出的）

// 清理槽位表：只丢已退出且最旧的；运行中的绝不丢（proc_list 要列它们）。
// 不清理的话槽位（连同最多 64KB 输出）会随进程数无限增长。
// 调用方必须已持有 g_map_mu。
void trimLocked() {
    while (g_slots.size() > kKeepSlots) {
        bool removed = false;
        for (auto it = g_order.begin(); it != g_order.end(); ++it) {
            auto sit = g_slots.find(*it);
            if (sit == g_slots.end()) { g_order.erase(it); removed = true; break; }
            bool done = false;
            { std::lock_guard<std::mutex> lk(sit->second->mu); done = sit->second->done; }
            if (!done) continue;
            g_slots.erase(sit);
            g_order.erase(it);
            removed = true;
            break;
        }
        // 全在跑 ⇒ 不清理
        if (!removed) break;
    }
}

}  // namespace

std::shared_ptr<Slot> of(unsigned long pid, bool create) {
    std::lock_guard<std::mutex> lk(g_map_mu);
    auto it = g_slots.find(pid);
    if (it != g_slots.end()) return it->second;
    if (!create) return nullptr;
    auto s = std::make_shared<Slot>();
    s->pid = pid;
    g_slots[pid] = s;
    g_order.push_back(pid);
    trimLocked();
    return s;
}

std::string append(Slot* slot, const std::string& chunk) {
    const std::string text = memoc::util::bytesToUtf8Stream(&slot->pending, chunk);
    slot->out += text;
    if (slot->out_limit == 0 || slot->out.size() <= slot->out_limit) return text;
    // 裁到 3/4 水位而不是正好到上限：否则每写一个字节就要搬动整串（O(n²)）。
    const size_t keep = slot->out_limit * 3 / 4;
    size_t cut = slot->out.size() - keep;
    while (cut < slot->out.size() &&
           (static_cast<unsigned char>(slot->out[cut]) & 0xC0) == 0x80) ++cut;
    slot->out.erase(0, cut);
    slot->out_truncated = true;
    return text;
}

bool prepareLog(const std::string& abs_path, std::ofstream* out) {
    if (!out) return false;
    out->open(abs_path, std::ios::out | std::ios::binary | std::ios::trunc);
    return out->is_open();
}

void closeLog(Slot* slot) {
    if (!slot) return;
    std::lock_guard<std::mutex> lk(slot->mu);
    if (!slot->pending.empty()) {
        // 进程收尾：残留的半截字符按当前编码尽力解码，补进输出与日志。
        const std::string tail = memoc::util::bytesToUtf8(slot->pending);
        slot->pending.clear();
        const std::string text = append(slot, tail);
        if (slot->log_ofs.is_open()) {
            slot->log_ofs.write(text.data(), (std::streamsize)text.size());
        }
    }
    if (slot->log_ofs.is_open()) {
        slot->log_ofs.flush();
        slot->log_ofs.close();
    }
}

size_t limitOf(const AgentContext& ctx) {
    return ctx.proc_output_max_bytes > 0 ? (size_t)ctx.proc_output_max_bytes
                                         : kProcOutputMaxBytes;
}

}  // namespace agent::infra::builtin::proc_slot
