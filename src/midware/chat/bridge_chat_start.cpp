// midware/bridge_chat_start.cpp —— chat_start 的入口：解析第 3 参 → 委托起轮 → 回包。
// 起轮的装配链在 chat_round_launcher.cpp（后端队列续跑共用同一条路径）。
#include "../_util/midware.h"
#include "../_util/cef_utf8.h"           // P1:cefToUtf8 统一封装(防 Windows locale ANSI 转码)
#include "../config/agent_config.h"
#include "../_util/midware_internal.h"  // dispatch*Cmd + InjectSessionId + FrameIdentifierAsString
#include "../config/provider_store.h"     // 模型行主键(mid) → 模型行（旧协议 model_id 字符串反查）
#include "../uipc/model_cmd.h"           // 对话页模型下拉：chat_start [3] 的 JSON 键名（唯一词表）
#include "../upload/upload_files.h"      // <filelist> 标签解析（附件 / 粘贴图片进本轮）
#include "support/json_mini.h"           // 解析 chat_start [3] 的 {"model_ref":...}（真源路径）
#include "chat_round_launcher.h"         // LaunchChatRound：起一轮的公共路径

#include <string>

namespace midware {

// chat_start 的 [3] 承载可选 JSON：{"model_id":…,"project_id":…,"images":[…]}
// 🔴 本轮选中的模型：**模型行主键**（models.mid，整数，chat_start 第 3 参的 model_ref）。
//    兼容一版：老前端发的是 model_id 字符串 ⇒ 反查 mid（跨供应商同名取默认那条）。
void chooseChatModel(const std::shared_ptr<SessionEntry>& entry, const json_mini::Value& j,
                     const std::string& sid) {
    const json_mini::Value* mv = j.get(agent::uipc::kMFModelRef);
    if (mv && mv->type == json_mini::Value::Number) {
        const long long mid = static_cast<long long>(mv->num);
        if (mid <= 0 || entry->model_mid == mid) return;
        Log("[midware] chat_start sid=%s 选中模型 mid [%lld] -> [%lld]", sid.c_str(),
            entry->model_mid, mid);
        entry->model_mid = mid;
        return;
    }
    const json_mini::Value* sv = j.get(agent::uipc::kMFModelId);
    if (!sv || sv->type != json_mini::Value::String || sv->str.empty()) return;
    const long long mid = midware::provider_store::findMidByModelName(sv->str, nullptr);
    if (mid <= 0 || entry->model_mid == mid) return;
    Log("[midware] chat_start sid=%s 选中模型(旧协议 model_id=%s) -> mid [%lld]", sid.c_str(),
        sv->str.c_str(), mid);
    entry->model_mid = mid;
}

// chat_project_id 是「本次提问的工作目录」的真源 —— db_project_id 是建会话时落库绑定的，改不了。
// 缺省或非数字 ⇒ 保持 -1，回落 db_project_id 的既有行为。
void chooseChatProject(const std::shared_ptr<SessionEntry>& entry, const json_mini::Value& j,
                       const std::string& sid) {
    const json_mini::Value* pv = j.get(agent::uipc::kMFProjectId);
    if (!pv || pv->type != json_mini::Value::Number) return;
    const long long pid = static_cast<long long>(pv->num);
    if (entry->chat_project_id == pid) return;
    Log("[midware] chat_start sid=%s 会话项目 %lld -> %lld", sid.c_str(),
        entry->chat_project_id, pid);
    entry->chat_project_id = pid;
}

void takeChatImages(const std::shared_ptr<SessionEntry>& entry, const json_mini::Value& j,
                    const std::string& sid) {
    const json_mini::Value* iv = j.get("images");
    if (iv && iv->isArray()) {
        for (const auto& p : iv->arr) {
            if (p.type == json_mini::Value::String && !p.str.empty())
                entry->pending_images.push_back(p.str);
        }
    }
    if (!entry->pending_images.empty())
        Log("[midware] chat_start sid=%s 附加图片 %zu 张", sid.c_str(),
            entry->pending_images.size());
}

// 本轮并入上下文的「插入」信息：用户在队列面板点了「插入」⇒ 这条等当前轮结束后
// 作为补充信息并入下一轮（不落 messagelist，落 roundlist.insert_msg）。
void takeChatInsertMsg(const std::shared_ptr<SessionEntry>& entry, const json_mini::Value& j,
                        const std::string& sid) {
    const json_mini::Value* iv = j.get(agent::uipc::kMFInsertMsg);
    if (!iv || iv->type != json_mini::Value::String || iv->str.empty()) return;
    entry->insert_msg = iv->str;
    Log("[midware] chat_start sid=%s 插入信息 %zu 字", sid.c_str(), entry->insert_msg.size());
}

// 本轮消费掉的队列行 id：run 起来后删掉 ⇒ 已发生/正在发生的自然不在队列列表里、不可删。
void takeChatQueueIds(const std::shared_ptr<SessionEntry>& entry, const json_mini::Value& j,
                       const std::string& sid) {
    const json_mini::Value* qv = j.get(agent::uipc::kMFQueueIds);
    if (!qv || !qv->isArray()) return;
    entry->queue_ids.clear();
    for (const auto& v : qv->arr) {
        if (v.type != json_mini::Value::Number) continue;
        const long long id = static_cast<long long>(v.num);
        if (id > 0) entry->queue_ids.push_back(id);
    }
    if (!entry->queue_ids.empty())
        Log("[midware] chat_start sid=%s 消费队列 %zu 项", sid.c_str(), entry->queue_ids.size());
}

// extra 为空（老前端 / 无图）= 不改任何选择；但 pending_images 无论如何都要清空，否则上一轮的图
// 会「串场」到本轮。解析失败按「未指定」处理并出声 —— 静默当成默认会退化成「选了下拉没反应」。
void applyChatStartExtra(const std::shared_ptr<SessionEntry>& entry, const std::string& extra,
                         const std::string& sid) {
    entry->pending_images.clear();
    entry->queue_ids.clear();
    entry->insert_msg.clear();
    if (extra.empty()) return;
    json_mini::Value j;
    try {
        j = json_mini::parse(extra);
    } catch (const std::exception& ex) {
        Log("[midware] chat_start sid=%s extra 解析失败，按未指定处理: %s", sid.c_str(), ex.what());
        return;
    }
    if (!j.isObject()) return;
    chooseChatModel(entry, j, sid);
    chooseChatProject(entry, j, sid);
    takeChatImages(entry, j, sid);
    takeChatQueueIds(entry, j, sid);
    takeChatInsertMsg(entry, j, sid);
}

// R-⑩：从 `<wid>_` 前缀回写 window_id（激活 setSessionWindow）。
void updateWindowIdFromSession(const std::shared_ptr<SessionEntry>& entry,
                               const std::string& sid) {
    int w = 0;
    tryParseWindowIdPrefix(sid, w);
    if (w <= 0 || entry->window_id == w) return;
    entry->window_id = w;
    Log("chat_start: setSessionWindow sid=%s wid=%d", sid.c_str(), w);
}

// handleChatStart：取 entry → 应用 [3] 的 extra → 委托起轮。
bool handleChatStart(CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            int reqId,
                            std::string& result) {
    auto args = msg->GetArgumentList();
    const std::string content = cefToUtf8(args->GetString(2));
    const std::string extra   = cefToUtf8(args->GetString(3));
    Log("[midware] chat_start sid=%s reqId=%d task_len=%zu assemble=pending",
        sessionId.c_str(), reqId, content.size());
    auto entry = SessionRegistry::instance().getSession(sessionId);
    if (!entry) {
        Log("[midware] chat_start sid=%s reqId=%d assemble=session_not_found",
            sessionId.c_str(), reqId);
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"session not found\"}";
        return true;
    }
    applyChatStartExtra(entry, extra, sessionId);
    // 解析正文里的 <filelist> 标签：文本文件内容就地内联，图片路径收进 pending_images。
    // 🔴 必须在 applyChatStartExtra 之后做 —— 它会清空 pending_images。
    const upload::Resolved resolved = upload::resolveFileList(content);
    for (const std::string& img : resolved.images) entry->pending_images.push_back(img);
    updateWindowIdFromSession(entry, sessionId);
    LaunchChatRound(entry, AgentConfig::instance(), frame, resolved.text, reqId, result);
    return true;
}

} // namespace midware
