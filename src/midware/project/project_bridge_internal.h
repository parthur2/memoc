// project_bridge_internal.h —— 子分发器内部共享：JSON 回包构造、入参取值、各域命令声明。
#pragma once
#include "support/json_mini.h"
#include "../config/registry_store.h"
#include "../config/provider_store.h"
#include "../uipc/model_cmd.h"
#include <string>
#include <vector>

namespace midware {

namespace mcmd = agent::uipc;
using json_mini::Value;

// 子分发器入口（入参已是 JSON 串）：后台读线程也走这条 ⇒ 不依赖 CefProcessMessage。
// 参数：cmd = 命令名；argsJson = 入参 JSON 串；sessionId = 会话标识；reqId = 请求号；result = 回包。
// 返回：true = 已处理（result 已填）；false = 该 cmd 不归本分发器。
bool dispatchProjectCmdFromArgs(const std::string& cmd, const std::string& argsJson,
                                const std::string& sessionId, int reqId, std::string& result);

// ---- 回包构造：reqId 统一在 res() 里补，handler 只负责业务字段 ----
Value num(long long v);
Value str(const std::string& s);
Value boolean(bool b);
Value obj();
Value arr();
std::string res(Value o, int reqId);
std::string okRes(Value o, int reqId);
std::string errRes(const std::string& msg, int reqId, const std::string& reason = std::string());

// 错误回包带的**定位 ID**（用户 2026-11-01 要求「返回的错误把 ID 都带上」）。
// 🔴 错误文案只有一句话时没法知道是「哪个会话的哪条消息」⇒ ID 必须与错误同回包。
struct ErrorIds {
    long long   project_id = 0;
    std::string conversation_id;
    long long   msg_id = 0;
    long long   subid = 0;
    long long   round_id = 0;
    std::string module;   // 错误所属模块（如 "load_session_msgdetail"）
};
std::string errResWithIds(const std::string& msg, int reqId, const std::string& reason,
                          const ErrorIds& ids);

// 从**入参**里抽定位 ID（project_id / conversation_id / message_id / subid / round_id）。
// 🔴 存在的意义：让每个失败回包都能带上「是哪个会话的哪条消息」⇒ 排查不用猜。
// 参数：a = 命令入参；module = 错误所属模块（命令名）。返回：定位 ID 集合。
ErrorIds errorIdsOf(const Value& a, const std::string& module);

// 给**失败回包**（ok=false）就地补上定位 ID + 错误所属模块。
// 🔴 放在**分发层**统一做 ⇒ 所有命令都受益（逐个命令改必漏）。
// 参数：result = 回包 JSON（改写）；a = 命令入参；module = 错误所属模块（命令名）。
// 返回：是否真的改写了。
bool injectErrorIds(std::string& result, const Value& a, const std::string& module);

// ---- 入参取值：一律走这里，避免各处手写类型判断 ----
Value argObj(const std::string& raw);
long long getLL(const Value& o, const std::string& key, long long dflt = 0);
std::string getStr(const Value& o, const std::string& key, const std::string& dflt = std::string());
std::string getStrOr(const Value& o, const std::string& key, const std::string& dflt);
std::vector<std::string> getStrArr(const Value& o, const std::string& key);
std::string trimCopy(const std::string& s);

// ---- 行记录 → JSON（工作区 / 项目 / 会话）----
Value wsVal(const registry_store::WorkspaceInfo& w);
Value projVal(const registry_store::ProjectInfo& p);
Value sessVal(const registry_store::SessionInfo& s);
Value arrOf(const std::vector<Value>& rows);
std::vector<Value> strs(const std::vector<std::string>& v);

// ---- workspace / project 域 ----
std::string cmdListProjects(int reqId);
std::string cmdListWorkspaces(int reqId);
std::string cmdAddWorkspace(const Value& a, int reqId);
std::string cmdRenameWorkspace(const Value& a, int reqId);
std::string cmdDeleteWorkspace(const Value& a, int reqId);
std::string cmdAddProject(const Value& a, int reqId);
std::string cmdRenameProject(const Value& a, int reqId);
std::string cmdMoveProject(const Value& a, int reqId);
std::string cmdDeleteProject(const Value& a, int reqId);
std::string cmdRevealProject(const Value& a, int reqId);
std::string cmdProjectStats(const Value& a, int reqId);
std::string cmdPickFolder(const Value& a, int reqId);
std::string cmdPickImages(const Value& a, int reqId);
std::string cmdPickFiles(const Value& a, int reqId);
std::string cmdSaveUpfile(const Value& a, int reqId);

// ---- session 域 ----
std::string cmdListSessionsDb(const Value& a, int reqId);
std::string cmdDeleteSession(const Value& a, int reqId);
std::string cmdSetActiveWorkspace(const Value& a, int reqId);
std::string cmdClearInbox(int reqId);
std::string cmdRenameSession(const Value& a, int reqId);
std::string cmdCreateSessionInProject(const Value& a, int reqId);
std::string cmdLoadSessionHistory(const Value& a, int reqId);
std::string cmdLoadSessionTaskSteps(const Value& a, int reqId);
std::string cmdLoadSessionLogs(const Value& a, int reqId);
std::string cmdLoadSessionSubagents(const Value& a, int reqId);
std::string cmdLoadSessionMsgDetail(const Value& a, int reqId);
std::string cmdLoadSessionTree(const Value& a, int reqId);
std::string cmdSaveSessionDraft(const Value& a, int reqId);
std::string cmdLoadSessionDraft(const Value& a, int reqId);
std::string cmdSetSessionModel(const Value& a, int reqId);

// ---- 会话消息队列域（messagequeuelist：待发的用户消息）----
std::string cmdQueueAdd(const Value& a, int reqId);
std::string cmdQueueList(const Value& a, int reqId);
std::string cmdQueueUpdate(const Value& a, int reqId);
std::string cmdQueueDelete(const Value& a, int reqId);
std::string cmdQueueSetFlag(const Value& a, int reqId);
std::string cmdQueueTake(const Value& a, int reqId);
std::string cmdQueuePump(const Value& a, int reqId);

// ---- ui / 桌面壳域 ----
std::string cmdReadUiConfig(int reqId);
std::string cmdWriteUiConfig(const Value& a, int reqId);
std::string cmdSweepNow(const Value& a, int reqId);
std::string cmdPurgeDeletedSessions(const Value& a, int reqId);
std::string cmdSetWindowProjectTitle(const Value& a, int reqId);

// ---- 上下文压缩域（compress.yaml 配置 + 压缩测试台）----
std::string cmdReadCompressConfig(int reqId);
std::string cmdWriteCompressConfig(const Value& a, int reqId);
std::string cmdRestoreCompressConfig(int reqId);
std::string cmdRunCompressTest(const Value& a, int reqId);
std::string cmdRunCompressTestResult(const Value& a, int reqId);

// ---- 本机文件域（项目浏览：读文件 / 列目录 / 全项目搜索 / 打开所在目录）----
std::string cmdReadTextFile(const Value& a, int reqId);
std::string cmdListDir(const Value& a, int reqId);
std::string cmdSearchProjectFiles(const Value& a, int reqId);
std::string cmdRevealPath(const Value& a, int reqId);
std::string cmdOpenExternal(const Value& a, int reqId);

// ---- 模型库域（供应商 / 端点 / 模型）----
Value providerVal(const provider_store::ProviderRow& p);
Value endpointVal(const provider_store::EndpointRow& e);
Value modelVal(const provider_store::ModelRow& m);
std::string cmdProviderList(int reqId);
std::string cmdProviderSave(const Value& a, int reqId);
std::string cmdProviderUpdate(const Value& a, int reqId);
std::string cmdProviderDelete(const Value& a, int reqId);
std::string cmdEndpointList(const Value& a, int reqId);
std::string cmdEndpointSave(const Value& a, int reqId);
std::string cmdEndpointDelete(const Value& a, int reqId);
std::string cmdModelList(const Value& a, int reqId);
std::string cmdModelListAll(int reqId);
std::string cmdModelSave(const Value& a, int reqId);
std::string cmdModelDelete(const Value& a, int reqId);
std::string cmdModelDeleteByIds(const Value& a, int reqId);
std::string cmdFetchModels(const Value& a, int reqId);
std::string cmdTestChat(const Value& a, int reqId);

// ---- 本机文件访问域 ----
std::string cmdReadTextFile(const Value& a, int reqId);
std::string cmdListDir(const Value& a, int reqId);

// ---- 下载管理域（全局下载：列表 / 入队 / 暂停 / 继续 / 删除 / 清空 / 打开）----
std::string cmdDownloadList(int reqId);
std::string cmdDownloadEnqueue(const Value& a, int reqId);
std::string cmdDownloadPause(const Value& a, int reqId);
std::string cmdDownloadResume(const Value& a, int reqId);
std::string cmdDownloadDelete(const Value& a, int reqId);
std::string cmdDownloadClearTrash(int reqId);
std::string cmdDownloadOpen(const Value& a, int reqId);

// ---- 语言与版本域（runtime：列表 / 切换 / 安装 / 删除 / 刷新 / 添加 / 清理）----
std::string cmdRuntimeList(const Value& a, int reqId);
std::string cmdRuntimeActivate(const Value& a, int reqId);
std::string cmdRuntimeInstall(const Value& a, int reqId);
std::string cmdRuntimeRemove(const Value& a, int reqId);
std::string cmdRuntimeRemoveResult(const Value& a, int reqId);
std::string cmdRuntimeRefresh(const Value& a, int reqId);
std::string cmdRuntimeRefreshResult(const Value& a, int reqId);
std::string cmdRuntimeScanSystem(const Value& a, int reqId);
std::string cmdRuntimeScanSystemResult(const Value& a, int reqId);
std::string cmdRuntimeScanLocal(const Value& a, int reqId);
std::string cmdRuntimeScanLocalResult(const Value& a, int reqId);
std::string cmdRuntimeAdd(const Value& a, int reqId);
std::string cmdRuntimeCleanup(int reqId);
std::string cmdRuntimeCleanupResult(const Value& a, int reqId);

// ---- 技能域（skill：已装列表 / 卸载 / 搜索 / 安装）----
std::string cmdSkillList(int reqId);
std::string cmdSkillRemove(const Value& a, int reqId);
std::string cmdSkillSearch(const Value& a, int reqId);
std::string cmdSkillInstall(const Value& a, int reqId);

// ---- 提示/事件日志域（toast_log：前端提示落库 + 查最近若干条）----
std::string cmdLogToast(const Value& a, int reqId);
std::string cmdListToastLog(const Value& a, int reqId);

}  // namespace midware
