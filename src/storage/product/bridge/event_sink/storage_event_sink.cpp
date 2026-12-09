


#include "storage/product/bridge/event_sink/storage_event_sink.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string_view>

#include "support/yaml_mini.h"

#include "storage/product/bridge/event_sink/db_degrade_log.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"
#include "storage/product/project/message/message_store.h"
#include "storage/product/project/op_log/op_log_store.h"
#include "storage/product/project/round/round_store.h"
#include "storage/product/project/session/session_store.h"
#include "storage/product/project/subagent/subagent_store.h"
#include "storage/product/project/tool_call/tool_call_store.h"
#include "support/error_detail.h"

namespace agent::storage::product::bridge {







namespace {

struct Resolved {
    std::string s;
    long long   n = 0;
    double      f = 0.0;
    bool        is_num = false;
    bool        is_flt = false;
};


Resolved resolveCtxArg(std::string_view f, const StorageEvent& ev) {
    Resolved r;
    auto fillStr = [&](const std::string& v) { r.s = v; };
    auto fillNum = [&](long long v) { r.n = v; r.is_num = true; r.s = std::to_string(v); };
    if (f == "project_id")      { fillNum(ev.ctx.project_id); return r; }
    if (f == "conversation_id") {
        r.n = ev.ctx.conversation_id;
        r.s = std::to_string(ev.ctx.conversation_id);
        r.is_num = true;
        return r;
    }
    if (f == "round_id")        { fillNum(ev.ctx.round_id); return r; }
    if (f == "session_id")      { fillNum(0); return r; }
    if (f == "message_id")      { fillNum(ev.ctx.message_id); return r; }
    if (f == "llm.model")       { fillStr(ev.ctx.llm.model); return r; }
    fillStr("");
    return r;
}


Resolved resolveEvArg(std::string_view f, const StorageEvent& ev) {
    Resolved r;
    auto fillStr = [&](const std::string& v) { r.s = v; };
    auto fillNum = [&](long long v) { r.n = v; r.is_num = true; r.s = std::to_string(v); };
    auto fillFlt = [&](double v)    { r.f = v; r.is_num = true; r.is_flt = true; };
    if (f == "text")             { fillStr(ev.text); return r; }
    if (f == "model_id")         { fillStr(ev.model_id); return r; }
    if (f == "systemmsg")        { fillStr(ev.systemmsg); return r; }
    if (f == "usermsg")          { fillStr(ev.usermsg); return r; }
    if (f == "log_level")        { fillStr(ev.log_level); return r; }
    if (f == "log_msg")          { fillStr(ev.log_msg); return r; }
    if (f == "role")             { fillStr(ev.role.empty() ? "assistant" : ev.role); return r; }
    if (f == "result_summary")   { fillStr(ev.result_summary); return r; }
    if (f == "round_content")    { fillStr(ev.round_content); return r; }
    if (f == "title")            { fillStr(ev.title); return r; }
    if (f == "file_changes_xml") { fillStr(ev.file_changes_xml); return r; }
    if (f == "tasksteps_xml")    { fillStr(ev.tasksteps_xml); return r; }
    if (f == "round_toolcalls")  { fillStr(ev.round_toolcalls); return r; }
    if (f == "round_section")    { fillStr(ev.round_section); return r; }
    if (f == "round_usage")      { fillStr(ev.round_usage); return r; }
    if (f == "round_compressed_ctx") { fillStr(ev.round_compressed_ctx); return r; }
    if (f == "round_error")      { fillStr(ev.round_error); return r; }
    if (f == "round_compress_think") { fillStr(ev.round_compress_think); return r; }
    if (f == "round_compress_content") { fillStr(ev.round_compress_content); return r; }
    if (f == "sub_title")        { fillStr(ev.sub_title); return r; }
    if (f == "sub_message")      { fillStr(ev.sub_message); return r; }
    if (f == "sub_summary")      { fillStr(ev.sub_summary); return r; }
    if (f == "sub_result")       { fillStr(ev.sub_result); return r; }
    if (f == "sub_result_summary") { fillStr(ev.sub_result_summary); return r; }
    if (f == "sub_errormsg")     { fillStr(ev.sub_errormsg); return r; }
    if (f == "sub_file_changes") { fillStr(ev.sub_file_changes); return r; }

    if (f == "tc_spec")          { fillStr("__tc_spec__"); return r; }
    if (f == "usage_tokens")     { fillNum(ev.usage_tokens); return r; }
    if (f == "performtk")        { fillFlt(ev.performtk); return r; }
    if (f == "session_status")   { fillNum(ev.session_status); return r; }
    if (f == "sub_id")           { fillNum(ev.sub_id); return r; }
    if (f == "subid")            { fillNum(ev.subid); return r; }
    if (f == "sub_agent_id")     { fillNum(ev.sub_agent_id); return r; }
    if (f == "sub_modelid")      { fillNum(ev.sub_modelid); return r; }
    if (f == "sub_runstatus")    { fillNum(ev.sub_runstatus); return r; }
    fillStr("");
    return r;
}


Resolved resolveArg(const std::string& path, const StorageEvent& ev) {
    if (path.size() > 4 && path.compare(0, 4, "ctx.") == 0)
        return resolveCtxArg(std::string_view(path).substr(4), ev);
    if (path.size() > 3 && path.compare(0, 3, "ev.") == 0)
        return resolveEvArg(std::string_view(path).substr(3), ev);
    Resolved r;
    r.s = path;
    return r;
}

inline agent::storage::model::ToolCallSpec buildTcSpec(const StorageEvent& ev) {
    agent::storage::model::ToolCallSpec s;
    s.tool_name    = ev.tool_name;
    s.input        = ev.tool_input;
    s.output       = ev.tool_output;
    s.duration_ms  = ev.tool_duration_ms;
    s.ok           = ev.tool_ok;
    s.errormsg     = ev.tool_error;
    s.tag          = ev.tool_tag;
    return s;
}

// 工具调用缓存键：主会话与子 Agent 可能撞 (会话,轮号,消息号,工具 id) ⇒ 键里带 subid 区分。
std::string toolCacheId(const StorageEvent& ev) {
    return ev.tool_call_id + "#" + std::to_string(ev.subid);
}

}






using DispatchFn = std::function<bool(StorageEventSink& sink, agent::storage::Storage& st,
                                      const StorageEvent& ev,
                                      const std::vector<std::string>& args, std::string* err)>;

// 一条路由：派发函数 + 它**要求**的 yaml 参数个数。
// 🔴 argc 是「代码 ↔ yaml」的契约：yaml 参数个数对不上 ⇒ **不派发**（记 oplog 警告），
//    否则派发函数读 args[i] 会越界（访问违例 ⇒ 整个进程挂掉）。
struct DispatchEntry {
    DispatchFn fn;
    size_t    argc = 0;
};

namespace {








// args: pid,conv_id,round_no,model_id,systemmsg,usermsg,subid,messageId
// 幂等：业务键命中已有行则覆盖信封列，不新建行（model 层保证）。
bool d_round_ensure(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                    const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    auto a6 = resolveArg(args[6], ev);
    auto a7 = resolveArg(args[7], ev);
    const long long id = st.rounds(a0.n).ensure(a0.n, a1.n, (int)a2.n, (int)a6.n, a7.n,
                                                 a3.s, a4.s, a5.s, err);
    return id > 0;
}
// args: project_id,conv_id,round_no,systemmsg,usermsg,usage_tokens,performtk,subid
bool d_round_updateLLM(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                        const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    auto a6 = resolveArg(args[6], ev);
    auto a7 = resolveArg(args[7], ev);
    long long ut = a5.is_num ? (a5.is_flt ? (long long)a5.f : a5.n) : 0;
    return st.rounds(a0.n).updateLLM(a0.n, a1.n, (int)a7.n, (int)a2.n, a3.s, a4.s, ut, a6.f, err);
}
// args: project_id,conv_id,round_no,text,subid
bool d_round_appendThink(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                          const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).appendThink(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}
// args: project_id,conv_id,round_no,text,subid
bool d_round_appendContent(StorageEventSink& sink, agent::storage::Storage& st,
                            const StorageEvent& ev,
                            const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).appendContent(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}
// args: project_id,conv_id,round_no,round_toolcalls,subid
bool d_round_setToolCalls(StorageEventSink& sink, agent::storage::Storage& st,
                           const StorageEvent& ev,
                           const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).setToolCalls(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}
// args: project_id,conv_id,round_no,round_section,subid
bool d_round_setSection(StorageEventSink& sink, agent::storage::Storage& st,
                         const StorageEvent& ev,
                         const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).setSection(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}
// args: project_id,conv_id,round_no,round_usage,subid
bool d_round_setUsage(StorageEventSink& sink, agent::storage::Storage& st,
                      const StorageEvent& ev,
                      const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).setUsage(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}
// args: project_id,conv_id,round_no,round_compressed_ctx,subid
bool d_round_setCompressedCtx(StorageEventSink& sink, agent::storage::Storage& st,
                               const StorageEvent& ev,
                               const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.rounds(a0.n).setCompressedCtx(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
}


// args: project_id,conv_id,round_no,round_error,subid
bool d_round_setError(StorageEventSink& sink, agent::storage::Storage& st,
                       const StorageEvent& ev,
                       const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    const bool ok = st.rounds(a0.n).setError(a0.n, a1.n, (int)a4.n, (int)a2.n, a3.s, err);
    // 🔴 本轮报错 ⇒ 也在**所属消息**上留一份错误明细（用户 2026-11-01 要求：
    //    messagelist.errordata 存「错误原因 + 所属模块 + 定位 ID」）。
    if (ok && !a3.s.empty() && ev.ctx.message_id > 0) {
        memoc::util::errdetail::ErrorDetail d;
        d.reason = a3.s;
        d.module = "agent.round";
        d.project_id = a0.n;
        d.conversation_id = std::to_string(a1.n);
        d.msg_id = ev.ctx.message_id;
        d.round_id = a2.n;
        st.messages(a0.n).setErrorData(a0.n, std::to_string(a1.n), ev.ctx.message_id,
                                      memoc::util::errdetail::encode(d), nullptr);
    }
    return ok;
}

// args: pid,conv_id,round_no,subid,messageId,model_id,systemmsg,usermsg,think,content,usage,usage_tokens,performtk
bool d_round_insertCompressRound(StorageEventSink& sink, agent::storage::Storage& st,
                                 const StorageEvent& ev, const std::vector<std::string>& args,
                                 std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    auto a6 = resolveArg(args[6], ev);
    auto a7 = resolveArg(args[7], ev);
    auto a8 = resolveArg(args[8], ev);
    auto a9 = resolveArg(args[9], ev);
    auto a10 = resolveArg(args[10], ev);
    auto a11 = resolveArg(args[11], ev);
    auto a12 = resolveArg(args[12], ev);
    agent::storage::model::entity::CompressRoundSpec spec;
    spec.model_id = a5.s;
    spec.systemmsg = a6.s;
    spec.usermsg = a7.s;
    spec.think = a8.s;
    spec.content = a9.s;
    spec.usage_json = a10.s;
    spec.usage_tokens = a11.is_num ? (a11.is_flt ? (long long)a11.f : a11.n) : 0;
    spec.performtk = a12.f;
    const long long id = st.rounds(a0.n).insertCompressRound(a0.n, a1.n, (int)a2.n, (int)a3.n,
                                                              a4.n, spec, err);
    return id > 0;
}

// args: pid,sid,cid,round,role,content,result_summary,model_id
bool d_message_append(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                       const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    auto a6 = resolveArg(args[6], ev);
    auto a7 = resolveArg(args[7], ev);
    return st.messages(a0.n).append(a0.n, a1.n, a2.s, (int)a3.n, a4.s, a5.s, a6.s, a7.s, err) > 0;
}
// args: project_id,cid,message_id,file_changes_xml
bool d_message_setFileChanges(StorageEventSink& sink, agent::storage::Storage& st,
                               const StorageEvent& ev,
                               const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    return st.messages(a0.n).setFileChanges(a0.n, a1.s, a2.n, a3.s, err);
}
// args: project_id,cid,message_id,tasksteps_xml
bool d_message_setTaskSteps(StorageEventSink& sink, agent::storage::Storage& st,
                             const StorageEvent& ev,
                             const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    return st.messages(a0.n).setTaskSteps(a0.n, a1.s, a2.n, a3.s, err);
}


// args: project_id,cid,round_id,message_id,subid,tc_spec
// 同一个工具调用只落一行:先"报调用"(建行)再"报结果"(补 output/status)
// 已有行:只有"结果上报"才回写,"调用上报"重复到达直接忽略(不重复建行)
bool d_toolcall_append(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                        const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    (void)resolveArg(args[5], ev);
    auto spec = buildTcSpec(ev);
    const bool is_result = (ev.kind == StorageEventKind::ToolResultReported);
    const std::string cache_id = toolCacheId(ev);
    const long long exist = sink.toolRowOf(a0.n, ev.ctx.conversation_id, ev.ctx.round_id,
                                           ev.ctx.message_id, cache_id, ev.tool_name);
    if (exist > 0) {
        if (!is_result) return true;
        return st.toolcalls(a0.n).setResult(a0.n, exist, ev.tool_output,
                                            ev.tool_ok ? "done" : "error",
                                            ev.tool_error, ev.tool_duration_ms, err);
    }
    long long id = st.toolcalls(a0.n).append(a0.n, a1.n, (int)a2.n, a3.n, a4.n, spec, err);
    if (id > 0) {
        sink.setToolRow(a0.n, ev.ctx.conversation_id, ev.ctx.round_id, ev.ctx.message_id,
                        cache_id, ev.tool_name, id);
    }
    return id > 0;
}


// args: pid,cid,messageId,round,logtype,content
bool d_oplog_append(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                     const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    return st.oplogs(a0.n).append(a0.n, a1.n, a2.n, (int)a3.n, a4.s, a5.s, err) > 0;
}


// args: project_id,sid,session_status
bool d_session_updateStatus(StorageEventSink& sink, agent::storage::Storage& st,
                             const StorageEvent& ev,
                             const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    return st.sessions(a0.n).updateStatus(a0.n, a1.n, (int)a2.n, err);
}
// args: project_id,sid,title
bool d_session_renameSession(StorageEventSink& sink, agent::storage::Storage& st,
                              const StorageEvent& ev,
                              const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    return st.sessions(a0.n).renameSession(a0.n, a1.n, a2.s, err);
}


// args: project_id,cid,msg_id,agent_id,modelid,title,message
// 🔴 launch_kind / resumed_from 事件里没有 ⇒ 落 0（读侧按 toolcalls 出参反推派生方式）。
bool d_subagent_create(StorageEventSink& sink, agent::storage::Storage& st, const StorageEvent& ev,
                        const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    auto a5 = resolveArg(args[5], ev);
    auto a6 = resolveArg(args[6], ev);
    return st.subagents(a0.n).create(a0.n, a1.n, a2.n, a3.n, a4.n, 0, 0, a5.s, a6.s, err) > 0;
}
// args: project_id,sub_id,sub_summary,sub_result,sub_result_summary
bool d_subagent_setResult(StorageEventSink& sink, agent::storage::Storage& st,
                           const StorageEvent& ev,
                           const std::vector<std::string>& args, std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    auto a4 = resolveArg(args[4], ev);
    return st.subagents(a0.n).setResult(a0.n, a1.n, a2.s, a3.s, a4.s, err);
}
// args: project_id,sub_id,runstatus,errormsg
bool d_subagent_setState(StorageEventSink& sink, agent::storage::Storage& st,
                          const StorageEvent& ev, const std::vector<std::string>& args,
                          std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    auto a3 = resolveArg(args[3], ev);
    return st.subagents(a0.n).setState(a0.n, a1.n, (int)a2.n, a3.s, err);
}
// args: project_id,sub_id,file_changes
bool d_subagent_setFileChanges(StorageEventSink& sink, agent::storage::Storage& st,
                                const StorageEvent& ev, const std::vector<std::string>& args,
                                std::string* err) {
    auto a0 = resolveArg(args[0], ev);
    auto a1 = resolveArg(args[1], ev);
    auto a2 = resolveArg(args[2], ev);
    return st.subagents(a0.n).setFileChanges(a0.n, a1.n, a2.s, err);
}


const std::unordered_map<std::string, DispatchEntry>& dispatchTable() {
    static const std::unordered_map<std::string, DispatchEntry> kTable = {
        {"round|ensure",         {d_round_ensure, 8}},
        {"round|updateLLM",      {d_round_updateLLM, 8}},
        {"round|appendThink",    {d_round_appendThink, 5}},
        {"round|appendContent",  {d_round_appendContent, 5}},
        {"round|setToolCalls",   {d_round_setToolCalls, 5}},
        {"round|setSection",     {d_round_setSection, 5}},
        {"round|setUsage",       {d_round_setUsage, 5}},
        {"round|setCompressedCtx", {d_round_setCompressedCtx, 5}},
        {"round|setError",       {d_round_setError, 5}},
        {"round|insertCompressRound", {d_round_insertCompressRound, 13}},
        {"message|append",       {d_message_append, 8}},
        {"message|setFileChanges", {d_message_setFileChanges, 4}},
        {"message|setTaskSteps", {d_message_setTaskSteps, 4}},
        {"toolcall|append",      {d_toolcall_append, 6}},
        {"oplog|append",         {d_oplog_append, 6}},
        {"session|updateStatus", {d_session_updateStatus, 3}},
        {"session|renameSession", {d_session_renameSession, 3}},
        {"subagent|create",      {d_subagent_create, 7}},
        {"subagent|setResult",   {d_subagent_setResult, 5}},
        {"subagent|setState",    {d_subagent_setState, 4}},
        {"subagent|setFileChanges", {d_subagent_setFileChanges, 3}},
    };
    return kTable;
}


bool fallbackOplog(const StorageEvent& ev, const std::string& reason, std::string* err) {
    auto& st = agent::storage::Storage::instance();
    // 🔴 连 oplog 都写不进去 ⇒ 降级落盘 + 记日志（**所有异常都必须有日志**）。
    if (!st.ok() || ev.ctx.project_id < 0) {
        degradeStoreWrite(ev, "oplog/append", reason);
        return true;
    }
    std::string e;
    std::string msg = reason + " kind=" + std::to_string((int)ev.kind);
    long long id = st.oplogs(ev.ctx.project_id).append(ev.ctx.project_id,
        ev.ctx.conversation_id, ev.ctx.message_id, (int)ev.ctx.round_id, "warn", msg, &e);
    if (id <= 0) {
        degradeStoreWrite(ev, "oplog/append", e.empty() ? reason : (reason + " (" + e + ")"));
        return true;
    }
    if (err) *err = reason + " (" + e + ")";
    return true;
}

}





StorageEventSink& StorageEventSink::instance() {
    static StorageEventSink s;
    return s;
}

static const char* kindToString(StorageEventKind k) {
    switch (k) {
        case StorageEventKind::RoundEnvelope:        return "RoundEnvelope";
        case StorageEventKind::RoundLLMFinished:     return "RoundLLMFinished";
        case StorageEventKind::RoundToolCallsReported: return "RoundToolCallsReported";
        case StorageEventKind::RoundSectionReported: return "RoundSectionReported";
        case StorageEventKind::RoundUsageReported:   return "RoundUsageReported";
        case StorageEventKind::RoundCompressedCtxReported: return "RoundCompressedCtxReported";
        case StorageEventKind::RoundErrorReported: return "RoundErrorReported";
        case StorageEventKind::RoundCompressReported: return "RoundCompressReported";
        case StorageEventKind::ReasoningDelta:       return "ReasoningDelta";
        case StorageEventKind::ContentDelta:         return "ContentDelta";
        case StorageEventKind::ToolCallReported:     return "ToolCallReported";
        case StorageEventKind::ToolResultReported:   return "ToolResultReported";
        case StorageEventKind::LogReported:           return "LogReported";
        case StorageEventKind::SessionStatusChanged: return "SessionStatusChanged";
        case StorageEventKind::RoundFinished:        return "RoundFinished";
        case StorageEventKind::UserMessageReported:  return "UserMessageReported";
        case StorageEventKind::FileChangesReported:  return "FileChangesReported";
        case StorageEventKind::TaskStepsReported:    return "TaskStepsReported";
        case StorageEventKind::TitleReported:        return "TitleReported";
        case StorageEventKind::SubagentStarted:      return "SubagentStarted";
        case StorageEventKind::SubagentFinished:     return "SubagentFinished";
        case StorageEventKind::SubagentStateChanged: return "SubagentStateChanged";
        case StorageEventKind::SubagentFileChanges:  return "SubagentFileChanges";
    }
    return "";
}

bool StorageEventSink::consume(const StorageEvent& ev, std::string* err) {
    if (!initialized_) {
        std::string e;
        init(&e);
    }
    if (mappings_.empty()) {
        return fallbackOplog(ev, "no mappings loaded", err);
    }
    const std::string kind_s = kindToString(ev.kind);
    const RouteMapping* match = nullptr;
    for (const auto& m : mappings_) if (m.event == kind_s) { match = &m; break; }
    if (!match) {
        return fallbackOplog(ev, "no mapping for event " + kind_s, err);
    }
    return dispatch(*match, ev, err);
}

bool StorageEventSink::dispatch(const RouteMapping& m, const StorageEvent& ev, std::string* err) {
    auto& table = dispatchTable();
    auto it = table.find(m.store + "|" + m.method);
    if (it == table.end()) {
        return fallbackOplog(ev, "unknown route: " + m.store + "/" + m.method, err);
    }
    // 🔴 yaml 参数个数必须与代码约定的一致：少了 ⇒ 派发函数读 args[i] 会越界（进程崩）。
    //    不一致就不派发（记 oplog 警告），绝不带着半截参数去写库。
    if (m.args.size() != it->second.argc) {
        return fallbackOplog(ev, "route args mismatch: " + m.store + "/" + m.method, err);
    }
    auto& st = agent::storage::Storage::instance();
    const std::string route = m.store + "/" + m.method;
    if (!st.ok()) {
        degradeStoreWrite(ev, route, "storage not open");
        return true;
    }
    // 🔴 写库失败**不判 Agent 对话失败**：降级落盘 + 记日志 ⇒ 这里恒返回 true。
    //    异常也一并吞掉记日志（落库异常不该把整轮对话带崩）。
    std::string werr;
    bool ok = false;
    try {
        ok = it->second.fn(*this, st, ev, m.args, &werr);
    } catch (const std::exception& e) {
        werr = std::string("exception: ") + e.what();
    } catch (...) {
        werr = "unknown exception";
    }
    if (!ok) degradeStoreWrite(ev, route, werr.empty() ? "write failed" : werr);
    return true;
}


std::string StorageEventSink::toolKey(long long pid, long long conv_id, long long round_id,
                                      long long message_id, const std::string& tool_call_id,
                                      const std::string& tool_name) const {

    const std::string id = tool_call_id.empty() ? ("name:" + tool_name) : ("id:" + tool_call_id);
    return std::to_string(pid) + ":" + std::to_string(conv_id) + ":" +
           std::to_string(round_id) + ":" + std::to_string(message_id) + ":" + id;
}

long long StorageEventSink::toolRowOf(long long pid, long long conv_id, long long round_id,
                                      long long message_id, const std::string& tool_call_id,
                                      const std::string& tool_name) const {
    auto it = tool_rows_.find(toolKey(pid, conv_id, round_id, message_id, tool_call_id, tool_name));
    return it == tool_rows_.end() ? 0 : it->second;
}

void StorageEventSink::setToolRow(long long pid, long long conv_id, long long round_id,
                                  long long message_id, const std::string& tool_call_id,
                                  const std::string& tool_name, long long row_id) {
    if (row_id <= 0) return;
    tool_rows_[toolKey(pid, conv_id, round_id, message_id, tool_call_id, tool_name)] = row_id;
}

}
