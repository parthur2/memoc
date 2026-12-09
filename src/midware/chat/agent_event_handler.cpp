// agent_event_handler.cpp —— AgentEventBus 订阅 + uipc 推 frame + 累加器 + Step enrich + toolcalls 落库
// 实现思路:每个 Session 在 RunAgentSessionAndPostDone 开头 new AgentEventHandler,attach 到
// session->events();run 完后 detach + 把累加器值搬进 entry。
#include "agent_event_handler.h"
#include "../_util/midware.h"
#include "../config/session_store.h"
#include "../../agent/infra/infra.h"
#include "../../agent/product/agent.h"
#include "../../utils/support/json_path.h"
#include "../../utils/support/path_util.h"
#include "../../utils/support/section_text.h"
#include "../../utils/support/text_util.h"

#include <chrono>
#include <fstream>
#include <sstream>
#include <utility>

namespace midware {

namespace {

// now() 取 epoch 毫秒;用于算 latency。
long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// 文件快照的内容上限:超过只按行数净值兜底(避免大文件进内存)。
constexpr long long kMaxSnapBytes = 1024 * 1024;

// 项目内 → "./"+相对路径;项目外 → 绝对路径(都归一为正斜杠)。
// Windows 盘符/目录大小写不敏感 → 前缀匹配按不区分大小写比较。
std::string displayPath(const std::string& path, const std::string& project_dir) {
    auto toSlash = [](std::string s) {
        for (auto& c : s) if (c == '\\') c = '/';
        return s;
    };
    auto lower = [](std::string s) {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return s;
    };
    std::string a = toSlash(path);
    while (a.size() >= 2 && a[0] == '.' && a[1] == '/') a = a.substr(2);
    std::string b = toSlash(project_dir);
    while (b.size() > 1 && b.back() == '/') b.pop_back();
    if (!b.empty() && a.size() > b.size() && a[b.size()] == '/') {
        if (lower(a).compare(0, b.size(), b) == 0) return "./" + a.substr(b.size() + 1);
    }
    return a;
}

// diff 事件一次最多带多少行(超了截断并标 truncated)。
constexpr std::size_t kMaxDiffLines = 2000;

// 两段文本 → 逐行块(填进 out->hunks)。
// 算不出逐行内容(文本过大)时只标 truncated,交由调用方退回「只报增删行数」。
void buildDiffHunks(const std::string& before, const std::string& after,
                    FileChangeOutcome* out) {
    const auto ops = memoc::util::diffLineOps(before, after);
    if (ops.empty()) { out->truncated = true; return; }
    auto hunks = memoc::util::groupLineHunks(ops, 3);
    std::size_t kept = 0;
    for (const auto& h : hunks) {
        if (kept >= kMaxDiffLines) { out->truncated = true; break; }
        agent::uipc::DiffHunkWire w;
        w.os = h.old_start;
        w.ns = h.new_start;
        for (const auto& op : h.lines) {
            if (kept >= kMaxDiffLines) { out->truncated = true; break; }
            agent::uipc::DiffLineWire lw;
            lw.k = op.kind;
            lw.o = op.old_line;
            lw.n = op.new_line;
            lw.t = op.text;
            w.l.push_back(std::move(lw));
            ++kept;
        }
        out->hunks.push_back(std::move(w));
    }
}

// 读整个文件;读不到 → false。
bool readWholeFile(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    if (out) *out = ss.str();
    return true;
}

}  // namespace

AgentEventHandler::AgentEventHandler(std::shared_ptr<SessionEntry> entry,
                                     CefRefPtr<CefFrame> frame)
    : entry_(std::move(entry)), frame_(std::move(frame)) {}

AgentEventHandler::~AgentEventHandler() = default;

// 订阅 AgentEventBus 的全部事件种类，返回 token 列表（由 detach 统一退订）。
// self 供各 lambda 捕获本 handler 指针。
std::vector<agent::product::AgentEventBus::Token> AgentEventHandler::attach(
    agent::product::AgentEventBus& bus) {
    using Kind = agent::product::AgentEventKind;
    using Token = agent::product::AgentEventBus::Token;
    std::vector<Token> tokens;
    tokens.reserve(14);
    auto self = this;

    // ---- 流式文本/思考 ----
    tokens.push_back(bus.subscribe(Kind::TextDelta,
        [self](const agent::product::AgentEvent& e) { self->onTextDelta(e); }));
    tokens.push_back(bus.subscribe(Kind::ReasoningDelta,
        [self](const agent::product::AgentEvent& e) { self->onReasoningDelta(e); }));

    // ---- 轮次边界 ----
    tokens.push_back(bus.subscribe(Kind::RoundStart,
        [self](const agent::product::AgentEvent& e) { self->onRoundStart(e); }));
    tokens.push_back(bus.subscribe(Kind::RoundEnd,
        [self](const agent::product::AgentEvent& e) { self->onRoundEnd(e); }));
    tokens.push_back(bus.subscribe(Kind::RoundEvent,
        [self](const agent::product::AgentEvent& e) { self->onRoundEvent(e); }));

    // ---- 工具 ----
    tokens.push_back(bus.subscribe(Kind::ToolCallStart,
        [self](const agent::product::AgentEvent& e) { self->onToolCallStart(e); }));
    tokens.push_back(bus.subscribe(Kind::ToolExecuting,
        [self](const agent::product::AgentEvent& e) { self->onToolExecuting(e); }));
    tokens.push_back(bus.subscribe(Kind::ToolResult,
        [self](const agent::product::AgentEvent& e) { self->onToolResult(e); }));

    // ---- 日志 + 守卫 ----
    tokens.push_back(bus.subscribe(Kind::Log,
        [self](const agent::product::AgentEvent& e) { self->onLog(e); }));
    tokens.push_back(bus.subscribe(Kind::GuardAbort,
        [self](const agent::product::AgentEvent& e) { self->onGuardAbort(e); }));

    // ---- 辅助事件(progress/mode/attention)----
    tokens.push_back(bus.subscribe(Kind::Progress,
        [self](const agent::product::AgentEvent& e) { self->onProgress(e); }));
    tokens.push_back(bus.subscribe(Kind::Mode,
        [self](const agent::product::AgentEvent& e) { self->onMode(e); }));
    tokens.push_back(bus.subscribe(Kind::Attention,
        [self](const agent::product::AgentEvent& e) { self->onAttention(e); }));
    tokens.push_back(bus.subscribe(Kind::Compress,
        [self](const agent::product::AgentEvent& e) { self->onCompress(e); }));

    return tokens;
}

void AgentEventHandler::detach(agent::product::AgentEventBus& bus,
                               const std::vector<agent::product::AgentEventBus::Token>& tokens) {
    // 收口:把收集到的 file changes 聚成 XML,供 entry 落库 file_changes 字段。
    file_changes_xml_ = midware::buildChangelistXml(file_changes_);
    for (auto t : tokens) bus.unsubscribe(t);
}

// ==================== helpers ====================
void AgentEventHandler::appendAssistantText(const std::string& delta) {
    assistant_stream_text_.append(delta);
}

void AgentEventHandler::accumulateUsage(long long prompt_t, long long completion_t,
                                        long long ms) {
    if (prompt_t > 0)      acc_usage_tokens_ += prompt_t;
    if (completion_t > 0)  acc_completion_tokens_ += completion_t;
    if (ms > 0)            acc_latency_ms_ += ms;
}

ToolMeta AgentEventHandler::lookupToolMeta(const std::string& tool_name) {
    ToolMeta m{tool_name, tool_name, "", "", false};
    if (entry_) {
        std::string err;
        auto tools = agent::infra::Infra::instance().tools().listForSession(
                         entry_->registry_sid, {}, &err);
        for (const auto& t : tools) {
            if (t.name == tool_name) {
                m.name        = t.name;
                m.description = t.description.empty() ? t.name : t.description;
                m.target_path = t.target_path;
                m.note_path   = t.note_path;
                m.spawns_subagent = t.spawns_subagent;
                break;
            }
        }
    }
    return m;
}

std::string resolveTargetValue(const std::string& args_json, const std::string& path) {
    // 工具事件的**目标值**：target_path 是入参里的**字段路径**（"path" / "cmd" / "title" /
    // "tasks[0].title"），变更页按 target 聚合文件 —— 传字段名会让变更页显示 "path"
    // 而不是 "todo.html"。所以这里按路径从 arguments_json 取实际值。
    // 🔴 取不到（参数 JSON 本身是坏的 / 没有该字段）时必须回**空串**，不能回字段名：
    //    回字段名会让「变更」页多出一行叫 "path" 的假文件，也会让 file_changes 列
    //    落一条路径为 "path" 的假变更。空串的语义是「这个调用没有可归属的目标」。
    return memoc::util::jsonPathStringFromText(args_json, path);
}


std::string AgentEventHandler::projectDir() const {
    if (!entry_) return std::string();
    auto* sess = agent::product::Agent::instance().getSession(entry_->registry_sid);
    return sess ? sess->context().project_dir : std::string();
}

// 本轮内该工具调用的步号(1 起)。没登记过就现场登记一个。
int AgentEventHandler::stepIdOf(const std::string& tool_call_id) {
    auto it = tool_step_ids_.find(tool_call_id);
    if (it != tool_step_ids_.end()) return it->second;
    const int id = ++step_counter_;
    if (!tool_call_id.empty()) tool_step_ids_[tool_call_id] = id;
    return id;
}

// 改文件工具执行前:快照目标文件(改动前内容 + 行数)。
// 快照是算 +/- 行数的唯一依据 —— 执行后文件已被改写,事后无从取回旧内容。
void AgentEventHandler::snapshotBeforeEdit(const agent::infra::ToolCall& tc) {
    if (!isFileMutatingAction(tc.name)) return;
    const std::string raw_path = resolveTargetValue(tc.arguments_json, "path");
    if (raw_path.empty()) return;
    const std::string root = projectDir();
    const std::string abs = root.empty() ? raw_path : memoc::util::resolvePath(raw_path, root);
    FileSnapshot snap;
    snap.abs_path = abs;
    int lines = 0;
    if (memoc::util::fileSizeLines(abs, nullptr, &lines)) {
        snap.lines = lines;
        snap.existed = true;
        std::string content;
        if (readWholeFile(abs, &content) &&
            (long long)content.size() <= kMaxSnapBytes) {
            snap.content = std::move(content);
            snap.has_content = true;
        }
    }
    file_snaps_[tc.id] = std::move(snap);
}

// 快照对比:算增删行数 + 逐行块,填进 item 与 out(供 diff 事件发射)。
// snap:改动前快照;after:改动后内容;raw_path:工具参数里的原始路径;
// item:出参(本次改动条目);out:出参(diff 事件载荷,可空)。
void AgentEventHandler::fillDiffFromSnapshot(const FileSnapshot& snap, const std::string& after,
                                             const std::string& raw_path, FileChangeItem* item,
                                             FileChangeOutcome* out) {
    item->bytes_after = (long long)after.size();
    if (snap.has_content) {
        const auto d = memoc::util::diffLines(snap.content, after);
        item->add_lines = d.added;
        item->del_lines = d.removed;
        if (out) {
            out->path = item->path;
            out->target = raw_path;
            out->added = d.added;
            out->removed = d.removed;
            out->bytes_delta =
                (long long)after.size() - (long long)snap.content.size();
            buildDiffHunks(snap.content, after, out);
        }
    } else if (!snap.existed) {
        // 新建文件：改动前内容为空 ⇒ 整份文件都是新增行，逐行块**可算**（不需要快照）。
        const auto d = memoc::util::diffLines(std::string(), after);
        item->add_lines = d.added;
        item->del_lines = d.removed;
        if (out) {
            out->path = item->path;
            out->target = raw_path;
            out->added = d.added;
            out->removed = d.removed;
            out->bytes_delta = (long long)after.size();
            buildDiffHunks(std::string(), after, out);
        }
    } else {
        int lines = 0;
        memoc::util::fileSizeLines(snap.abs_path, nullptr, &lines);
        const int net = lines - snap.lines;
        if (net >= 0) item->add_lines = net;
        else          item->del_lines = -net;
        if (out) {
            // 快照超限 ⇒ 没有改动前内容 ⇒ 算不出逐行块,只报行数净值。
            out->path = item->path;
            out->target = raw_path;
            out->added = item->add_lines;
            out->removed = item->del_lines;
            out->truncated = true;
        }
    }
}

// 改文件工具执行后:算增删行数 + 改动后大小 + mtime,收进 changelist。
// 顺带把逐行块(±行数 + 每一行的增删)算进 out —— diff 事件的载荷就是它。
void AgentEventHandler::collectFileChange(const agent::infra::ToolCall& tc, bool ok,
                                          long long ms, FileChangeOutcome* out) {
    if (!isFileMutatingAction(tc.name)) return;
    const ToolMeta meta = lookupToolMeta(tc.name);
    FileChangeItem item;
    item.action      = tc.name;
    item.description = meta.description;
    item.ok          = ok;
    item.duration_ms = ms;

    auto it = file_snaps_.find(tc.id);
    const std::string raw_path = resolveTargetValue(tc.arguments_json, "path");
    if (it != file_snaps_.end()) {
        const FileSnapshot& snap = it->second;
        item.path = displayPath(snap.abs_path, projectDir());
        std::string after;
        if (readWholeFile(snap.abs_path, &after)) {
            fillDiffFromSnapshot(snap, after, raw_path, &item, out);
        }
        item.last_update = memoc::util::fileLastUpdate(snap.abs_path);
        file_snaps_.erase(it);
    } else {
        item.path = displayPath(raw_path, projectDir());
    }
    // 路径解析不出来(参数 JSON 是坏的 / 没有 path 字段)⇒ 无法把这次改动归属到某个文件,
    // 落一条空路径的假变更只会污染「变更」列表 ⇒ 整个条目丢弃。
    if (item.path.empty()) return;
    file_changes_.push_back(std::move(item));
}

// ==================== 流式文本 handler ====================
void AgentEventHandler::onTextDelta(const agent::product::AgentEvent& e) {
    if (e.text_delta.empty()) return;
    appendAssistantText(e.text_delta);
    // 推给前端的是**剥掉协议标签**的正文(标签内容保留):
    // agent yaml 的 resultsummary 开关打开后,模型会用 <resultsummary> 包裹总结,
    // 标签漏进气泡会被用户直接看见。
    std::string send = tag_filter_.feed(e.text_delta);
    if (e.last) {
        send += tag_filter_.flush();
        if (!send.empty() && send.back() != '\n') send.push_back('\n');
    }
    if (entry_ && !send.empty()) {
        EmitContent(entry_->session_id, send, e.round_no, e.chunk_index, e.tps, e.last);
    }
}

void AgentEventHandler::onReasoningDelta(const agent::product::AgentEvent& e) {
    if (e.text_delta.empty()) return;
    latest_reasoning_text_.append(e.text_delta);
    if (entry_) {
        EmitReasoning(entry_->session_id, e.text_delta, e.round_no, e.chunk_index,
                      e.tps, e.last);
    }
}

// ==================== 轮次边界 handler ====================
void AgentEventHandler::onRoundStart(const agent::product::AgentEvent& e) {
    cur_round_ = e.round_no > 0 ? e.round_no : (cur_round_ + 1);
    assistant_stream_text_.clear();
    latest_reasoning_text_.clear();
    // 步号按轮重算(每轮从 1 开始)—— 前端用 (round, step) 定位一次工具调用。
    step_counter_ = 0;
    tool_step_ids_.clear();
}

void AgentEventHandler::onRoundEnd(const agent::product::AgentEvent& e) {
    // RoundEnd 携带 e.round(完整 Round 数据),把 usage 累加进 midware 累加器
    // (token 消耗取服务端 usage 段;耗时取本轮 LLM 实际耗时)。
    const auto& r = e.round;
    accumulateUsage(r.usage_tokens, r.completion_tokens, r.latency_ms);
    // 轮次失败标记：LLM 调用失败(HTTP 错误等)/ 连续无完成信号 / guard 中断 ⇒ 这次 run 不是「正常做完」。
    if (r.failed) {
        last_round_failed_ = true;
        last_round_error_ = r.error;
    }
    // 🔴 交接文本：压缩摘要（内部 LLM 写的进度交接）最完整 ⇒ 优先用它；
    //    没有压缩（本轮没压过）才退回本轮正文。失败收口时把它回填给用户。
    if (r.compress.valid && !r.compress.content.empty()) {
        handoff_text_ = r.compress.content;
    } else if (!r.assistant.content.empty()) {
        handoff_text_ = r.assistant.content;
    } else if (!assistant_stream_text_.empty()) {
        handoff_text_ = assistant_stream_text_;
    } else if (r.failed && !r.error.empty()) {
        // 🔴 连正文都没有（模型只吐思考就失败）⇒ 至少把**失败原因**留给用户，
        //    别让这一轮在界面上完全空白（用户至少知道发生了什么）。
        handoff_text_ = "本轮未能完成：\n" + r.error;
    }
    // 本轮正文里的 tasksteps 块 → 最新步骤清单。
    // 协议块两种形态都认(XML / JSON),JSON 形态常被 ```json 围栏包着 —— 一并认。
    const std::string& body = r.assistant.content.empty() ? assistant_stream_text_
                                                          : r.assistant.content;
    const auto blk = memoc::util::section::parseTaskSteps(body);
    if (!blk.tp.empty()) {
        latest_tasksteps_text_ = blk.raw;
        // 即时推给前端：前端 reducer 早有 case 'tasksteps'，但发射端此前从未接 ⇒
        // 当前会话里步骤卡拿不到 LLM 自报的标题，只能退回「工具名列表」。
        if (entry_) EmitTaskSteps(entry_->session_id, blk.raw);
    }
    if (entry_) {
        // emit round-end(phase=end)：带本轮 usage 明细（与落 roundlist.usage 的是同一份）
        // ⇒ 前端当轮就能显示上下文占用，不必回查库（回查有「事件到了但还没落库」的竞态）。
        //
        // 🔴 轮号取 **Round 快照的 round_id**（= ctx.round_id）：RoundEnd 事件本身没带 round_no
        //    （恒为 0），拿它发会让前端把用量挂到 0 号轮上。
        const int maxR = max_rounds_ > 0 ? max_rounds_ : 1;
        const int roundNo = r.round_id > 0 ? static_cast<int>(r.round_id) : e.round_no;
        EmitRound(entry_->session_id, roundNo, maxR, "end", r.usage_json);
    }
}

void AgentEventHandler::onRoundEvent(const agent::product::AgentEvent& e) {
    if (e.begin) {
        cur_round_ = e.round_no > 0 ? e.round_no : (cur_round_ + 1);
        if (e.max_rounds > 0) max_rounds_ = e.max_rounds;
        assistant_stream_text_.clear();
        latest_reasoning_text_.clear();
    }
    if (entry_) {
        EmitRound(entry_->session_id, e.round_no,
                  e.max_rounds > 0 ? e.max_rounds : max_rounds_,
                  e.begin ? "begin" : "end");
    }
}

// ==================== 工具 handler ====================
void AgentEventHandler::onToolCallStart(const agent::product::AgentEvent& e) {
    if (e.tool_call.id.empty()) return;
    pending_tcs_[e.tool_call.id] = e.tool_call;
    // 登记步号：同一次调用的「运行中」事件与「结果」事件共用它，前端据此配对。
    stepIdOf(e.tool_call.id);
    if (entry_) {
        // 工具名 + 参数:约定推一条 req 等同"工具被 LLM 选中"
        EmitReq(entry_->session_id, e.tool_call.name);
    }
}

void AgentEventHandler::onToolExecuting(const agent::product::AgentEvent& e) {
    // 改文件工具:执行前先快照目标文件(算 +/- 行数用)
    snapshotBeforeEdit(e.tool_call);
    auto found = pending_tcs_.find(e.tool_call.id);
    const agent::infra::ToolCall& tc =
        (found == pending_tcs_.end()) ? e.tool_call : found->second;
    if (!entry_) return;
    // 「运行中」事件：结果未出,前端按 (round,step) 占位,结果到达后替换它。
    const ToolMeta meta = lookupToolMeta(tc.name);
    const int step = stepIdOf(tc.id);
    // 🔴 去重标签：以**执行事件**里的为准（pending 副本是流式期的快照，那会儿还没打标签）。
    const std::string tag = !tc.label.empty() ? tc.label : e.tool_call.label;
    // 记下 (轮号, 步号)：子 Agent 的实时流靠它定位到**这张工具卡**。
    tool_slots_[tc.id] = {cur_round_, step};
    EmitTool(entry_->session_id, tc.name,
             resolveTargetValue(tc.arguments_json, meta.target_path),
             tc.arguments_json, "", /*ok=*/true, /*ms=*/0,
             cur_round_, step, ToolDelta(), /*running=*/true,
             /*err=*/std::string(), /*note=*/std::string(), /*sub_rounds=*/0,
             /*is_scheduler=*/meta.spawns_subagent, tag);
}

void AgentEventHandler::onToolResult(const agent::product::AgentEvent& e) {
    agent::infra::ToolCall tc;
    auto found = pending_tcs_.find(e.tool_call.id);
    if (found != pending_tcs_.end()) {
        tc = found->second;
        pending_tcs_.erase(found);
    } else {
        // 没拿到 pair 时降级用 event 自身的
        tc = e.tool_call;
    }
    // 🔴 去重标签：以**结果事件**里的为准（pending 副本是流式期的快照，那会儿还没打标签）。
    if (tc.label.empty()) tc.label = e.tool_call.label;
    const ToolMeta meta = lookupToolMeta(tc.name);
    // toolcalls 表由 agent 侧 RoundPersister 统一落(AGENTS.md:RoundPersister 唯一写者);
    // 这里不再另写一行 —— 否则同一次工具调用会落两行,且这一行的 messageId 拿不到本轮 user 行 id。

    // 收 changelist(只对会改文件的工具:file_write / file_edit / file_*)。
    // 顺带算出 ±行数与逐行块(change)—— 供 tool 事件带 dl、diff 事件带 hunks。
    FileChangeOutcome change;
    collectFileChange(tc, e.tool_result.ok, e.tool_result.duration_ms, &change);

    // 推 frame
    if (entry_) {
        const int step = stepIdOf(tc.id);
        // 增量四元组：dl=行数净增量、db=字节增量、al/rm=新增/删除行数（各自独立）。
        ToolDelta delta;
        delta.dl = change.added - change.removed;
        delta.db = change.bytes_delta;
        delta.al = change.added;
        delta.rm = change.removed;
        // 悬浮框正文：工具自己声明取哪个入参（调度工具 = 任务书）。
        const std::string note = resolveTargetValue(tc.arguments_json, meta.note_path);
        // 子 Agent 的轮次数：调度工具的卡头要显示「(rN) N rounds」。
        const int sub_rounds = subRoundsOf(tc.id);
        EmitTool(entry_->session_id, tc.name,
                 resolveTargetValue(tc.arguments_json, meta.target_path),
                 tc.arguments_json, e.tool_result.output, e.tool_result.ok,
                 e.tool_result.duration_ms, cur_round_, step, delta,
                 /*running=*/false, e.tool_result.error, note, sub_rounds,
                 /*is_scheduler=*/meta.spawns_subagent, tc.label);
        // 逐行 diff：与 tool 事件同 (round, step) ⇒ 前端能把两者配到同一张卡片上。
        EmitDiff(entry_->session_id, cur_round_, step, change.target,
                 change.truncated, change.hunks);
    }
}

// 子 Agent 的轮次数：调度工具调用期间收到的子会话轮次（按 tool_call_id 归拢）。
int AgentEventHandler::subRoundsOf(const std::string& tool_call_id) {
    auto it = sub_ids_.find(tool_call_id);
    if (it == sub_ids_.end()) return 0;
    auto rit = sub_rounds_.find(it->second);
    return rit == sub_rounds_.end() ? 0 : rit->second;
}

// 子 Agent 的实时事件：定位到**那张调度工具卡** ⇒ 编码成 uipc 的 subagent 事件推给前端。
void AgentEventHandler::onSubAgentEvent(const agent::product::subagent::SubAgentEvent& ev) {
    if (!entry_) return;
    auto it = tool_slots_.find(ev.tool_call_id);
    if (it == tool_slots_.end()) return;
    const int parent_round = it->second.first;
    const int step = it->second.second;
    sub_ids_[ev.tool_call_id] = ev.subid;
    if (ev.kind == "round_begin" && ev.round > sub_rounds_[ev.subid]) {
        sub_rounds_[ev.subid] = ev.round;
    }
    agent::uipc::SubAgentWire w;
    w.sid = entry_->session_id;
    w.subid = ev.subid;
    w.sub_round = ev.round;
    w.kind = ev.kind;
    w.parent_round = parent_round;
    w.step_id = step;
    w.text = ev.text;
    w.action = ev.action;
    w.target = ev.target;
    w.output = ev.output;
    w.err = ev.err;
    w.ok = ev.ok;
    w.ms = ev.ms;
    w.status = ev.status;
    w.tokens = ev.tokens;
    w.tps = ev.tps;
    EmitSubAgent(w);
}

// ==================== 日志 + 守卫 ====================
void AgentEventHandler::onLog(const agent::product::AgentEvent& e) {
    if (entry_) {
        EmitLog(entry_->session_id, e.log.level, e.log.msg);
    }
    // 同步写 midware::Log 到 cef_app.log(同步落盘,便于后续查问题)
    const std::string& lvl = e.log.level.empty() ? std::string("info") : e.log.level;
    Log("[agent:%s] %s", lvl.c_str(), e.log.msg.c_str());
}

void AgentEventHandler::onGuardAbort(const agent::product::AgentEvent& e) {
    guard_aborted_ = true;
    if (entry_) {
        const std::string cat = e.guard_category.empty() ? std::string("guard")
                                                          : e.guard_category;
        EmitError(entry_->session_id, cat + ": aborted");
    }
}

// ==================== 辅助事件转发 ====================
void AgentEventHandler::onProgress(const agent::product::AgentEvent& e) {
    if (!entry_) return;
    EmitProgress(entry_->session_id, e.progress.label, e.progress.cur, e.progress.total);
}

void AgentEventHandler::onMode(const agent::product::AgentEvent& e) {
    if (!entry_) return;
    EmitMode(entry_->session_id, e.mode.name);
}

void AgentEventHandler::onAttention(const agent::product::AgentEvent& e) {
    if (!entry_) return;
    EmitAttention(entry_->session_id, e.attention.kind, e.attention.sound);
}

void AgentEventHandler::onCompress(const agent::product::AgentEvent& e) {
    if (!entry_) return;
    EmitCompress(entry_->session_id, e.compress.state, e.compress.label);
}

}  // namespace midware
