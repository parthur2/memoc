// project_bridge.cpp —— 子分发器入口：认领本桥命令并路由到各域实现。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"

namespace midware {

// 已知命令名集合（用于"是/不是本子分发器的职责"判定，避免前缀式误吞）
bool isProjectCmd(const std::string& c) {
    static const char* kCmds[] = {
        "list_projects", "add_project", "rename_project", "move_project", "delete_project",
        "reveal_project", "project_stats", "list_sessions_db", "delete_session", "rename_session",
        "create_session_in_project", "load_session_history", "load_session_logs", "clear_inbox",
        "load_session_tasksteps", "load_session_tree", "load_session_subagents",
        "load_session_msgdetail",
        "save_session_draft", "load_session_draft", "set_session_model",
        "queue_add", "queue_list", "queue_update", "queue_delete", "queue_set_flag", "queue_take",
        "queue_pump",
        "set_active_workspace",
        "list_workspaces", "add_workspace", "rename_workspace", "delete_workspace",
        "read_text_file",
        "list_dir",
        "search_project_files",
        "reveal_path",
        "open_external",
        "read_ui_config", "write_ui_config", "sweep_now", "purge_deleted_sessions", "set_window_project_title",
        "read_compress_config", "write_compress_config", "restore_compress_config",
        "run_compress_test", "run_compress_test_result",
        "pick_folder",
        "pick_images",
        "pick_files",
        "save_upfile",
        "download_list", "download_enqueue", "download_pause", "download_resume",
        "download_delete", "download_clear_trash", "download_open",
        "runtime_list", "runtime_activate", "runtime_install", "runtime_remove",
        "runtime_remove_result",
        "runtime_refresh", "runtime_refresh_result",
        "runtime_scan_system", "runtime_scan_system_result",
        "runtime_scan_local", "runtime_scan_local_result",
        "runtime_add", "runtime_cleanup", "runtime_cleanup_result",
        "skill_list", "skill_remove", "skill_search", "skill_install",
        "log_toast", "list_toast_log",
        mcmd::kMCmdProviderList, mcmd::kMCmdProviderSave, mcmd::kMCmdProviderUpdate,
        mcmd::kMCmdProviderDelete,
        mcmd::kMCmdEndpointList, mcmd::kMCmdEndpointSave, mcmd::kMCmdEndpointDelete,
        mcmd::kMCmdModelList, mcmd::kMCmdModelListAll, mcmd::kMCmdModelSave,
        mcmd::kMCmdModelDelete, mcmd::kMCmdModelDeleteByIds,
        mcmd::kMCmdFetchModels,
        mcmd::kMCmdTestChat,
    };
    for (const char* k : kCmds) if (c == k) return true;
    return false;
}

// 项目 / 工作区 / 会话元数据类。
bool dispatchWorkspaceCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "list_projects")    { result = cmdListProjects(reqId); return true; }
    if (cmd == "list_workspaces")  { result = cmdListWorkspaces(reqId); return true; }
    if (cmd == "add_workspace")    { result = cmdAddWorkspace(a, reqId); return true; }
    if (cmd == "rename_workspace") { result = cmdRenameWorkspace(a, reqId); return true; }
    if (cmd == "delete_workspace") { result = cmdDeleteWorkspace(a, reqId); return true; }
    if (cmd == "add_project")      { result = cmdAddProject(a, reqId); return true; }
    if (cmd == "rename_project")   { result = cmdRenameProject(a, reqId); return true; }
    if (cmd == "move_project")     { result = cmdMoveProject(a, reqId); return true; }
    if (cmd == "delete_project")   { result = cmdDeleteProject(a, reqId); return true; }
    if (cmd == "reveal_project")   { result = cmdRevealProject(a, reqId); return true; }
    if (cmd == "project_stats")    { result = cmdProjectStats(a, reqId); return true; }
    if (cmd == "list_sessions_db") { result = cmdListSessionsDb(a, reqId); return true; }
    if (cmd == "delete_session")   { result = cmdDeleteSession(a, reqId); return true; }
    if (cmd == "rename_session")   { result = cmdRenameSession(a, reqId); return true; }
    if (cmd == "clear_inbox")      { result = cmdClearInbox(reqId); return true; }
    if (cmd == "set_active_workspace") { result = cmdSetActiveWorkspace(a, reqId); return true; }
    return false;
}

// 会话读写 / 文件浏览类。
bool dispatchSessionCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "create_session_in_project") { result = cmdCreateSessionInProject(a, reqId); return true; }
    if (cmd == "load_session_history")      { result = cmdLoadSessionHistory(a, reqId); return true; }
    if (cmd == "load_session_tasksteps")    { result = cmdLoadSessionTaskSteps(a, reqId); return true; }
    if (cmd == "load_session_logs")         { result = cmdLoadSessionLogs(a, reqId); return true; }
    if (cmd == "load_session_tree")         { result = cmdLoadSessionTree(a, reqId); return true; }
    if (cmd == "load_session_subagents")    { result = cmdLoadSessionSubagents(a, reqId); return true; }
    if (cmd == "load_session_msgdetail")    { result = cmdLoadSessionMsgDetail(a, reqId); return true; }
    if (cmd == "save_session_draft")        { result = cmdSaveSessionDraft(a, reqId); return true; }
    if (cmd == "load_session_draft")        { result = cmdLoadSessionDraft(a, reqId); return true; }
    if (cmd == "set_session_model")         { result = cmdSetSessionModel(a, reqId); return true; }
    if (cmd == "read_text_file")            { result = cmdReadTextFile(a, reqId); return true; }
    if (cmd == "list_dir")                  { result = cmdListDir(a, reqId); return true; }
    if (cmd == "search_project_files")      { result = cmdSearchProjectFiles(a, reqId); return true; }
    if (cmd == "reveal_path")               { result = cmdRevealPath(a, reqId); return true; }
    if (cmd == "open_external")             { result = cmdOpenExternal(a, reqId); return true; }
    return false;
}

// 会话消息队列（待发的用户消息）。
bool dispatchQueueCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "queue_add")      { result = cmdQueueAdd(a, reqId); return true; }
    if (cmd == "queue_list")     { result = cmdQueueList(a, reqId); return true; }
    if (cmd == "queue_update")   { result = cmdQueueUpdate(a, reqId); return true; }
    if (cmd == "queue_delete")   { result = cmdQueueDelete(a, reqId); return true; }
    if (cmd == "queue_set_flag") { result = cmdQueueSetFlag(a, reqId); return true; }
    if (cmd == "queue_take")     { result = cmdQueueTake(a, reqId); return true; }
    if (cmd == "queue_pump")     { result = cmdQueuePump(a, reqId); return true; }
    return false;
}

// 桌面端专属（窗口标题 / 系统对话框 / 配置读写 / 立即清扫）。
bool dispatchDesktopCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "read_ui_config")           { result = cmdReadUiConfig(reqId); return true; }
    if (cmd == "write_ui_config")          { result = cmdWriteUiConfig(a, reqId); return true; }
    if (cmd == "sweep_now")                { result = cmdSweepNow(a, reqId); return true; }
    if (cmd == "purge_deleted_sessions")   { result = cmdPurgeDeletedSessions(a, reqId); return true; }
    if (cmd == "set_window_project_title") { result = cmdSetWindowProjectTitle(a, reqId); return true; }
    if (cmd == "pick_folder")              { result = cmdPickFolder(a, reqId); return true; }
    if (cmd == "pick_images")              { result = cmdPickImages(a, reqId); return true; }
    if (cmd == "pick_files")               { result = cmdPickFiles(a, reqId); return true; }
    if (cmd == "save_upfile")              { result = cmdSaveUpfile(a, reqId); return true; }
    if (cmd == "read_compress_config")      { result = cmdReadCompressConfig(reqId); return true; }
    if (cmd == "write_compress_config")     { result = cmdWriteCompressConfig(a, reqId); return true; }
    if (cmd == "restore_compress_config")  { result = cmdRestoreCompressConfig(reqId); return true; }
    if (cmd == "run_compress_test")         { result = cmdRunCompressTest(a, reqId); return true; }
    if (cmd == "run_compress_test_result")  { result = cmdRunCompressTestResult(a, reqId); return true; }
    return false;
}

// 模型管理（供应商 / 端点 / 模型库）。
bool dispatchModelCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == mcmd::kMCmdProviderList)    { result = cmdProviderList(reqId); return true; }
    if (cmd == mcmd::kMCmdProviderSave)    { result = cmdProviderSave(a, reqId); return true; }
    if (cmd == mcmd::kMCmdProviderUpdate)  { result = cmdProviderUpdate(a, reqId); return true; }
    if (cmd == mcmd::kMCmdProviderDelete)  { result = cmdProviderDelete(a, reqId); return true; }
    if (cmd == mcmd::kMCmdEndpointList)    { result = cmdEndpointList(a, reqId); return true; }
    if (cmd == mcmd::kMCmdEndpointSave)    { result = cmdEndpointSave(a, reqId); return true; }
    if (cmd == mcmd::kMCmdEndpointDelete)  { result = cmdEndpointDelete(a, reqId); return true; }
    if (cmd == mcmd::kMCmdModelList)       { result = cmdModelList(a, reqId); return true; }
    if (cmd == mcmd::kMCmdModelListAll)    { result = cmdModelListAll(reqId); return true; }
    if (cmd == mcmd::kMCmdModelSave)       { result = cmdModelSave(a, reqId); return true; }
    if (cmd == mcmd::kMCmdModelDelete)     { result = cmdModelDelete(a, reqId); return true; }
    if (cmd == mcmd::kMCmdModelDeleteByIds){ result = cmdModelDeleteByIds(a, reqId); return true; }
    if (cmd == mcmd::kMCmdFetchModels)     { result = cmdFetchModels(a, reqId); return true; }
    if (cmd == mcmd::kMCmdTestChat)        { result = cmdTestChat(a, reqId); return true; }
    return false;
}

// 下载管理域（全局下载列表 / 入队 / 暂停 / 继续 / 删除 / 清空 / 打开）。
bool dispatchDownloadCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "download_list")       { result = cmdDownloadList(reqId); return true; }
    if (cmd == "download_enqueue")    { result = cmdDownloadEnqueue(a, reqId); return true; }
    if (cmd == "download_pause")      { result = cmdDownloadPause(a, reqId); return true; }
    if (cmd == "download_resume")     { result = cmdDownloadResume(a, reqId); return true; }
    if (cmd == "download_delete")     { result = cmdDownloadDelete(a, reqId); return true; }
    if (cmd == "download_clear_trash"){ result = cmdDownloadClearTrash(reqId); return true; }
    if (cmd == "download_open")       { result = cmdDownloadOpen(a, reqId); return true; }
    return false;
}

// 语言与版本域（列表 / 切换 / 安装 / 删除 / 刷新 / 添加 / 清理）。
bool dispatchRuntimeCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "runtime_list")     { result = cmdRuntimeList(a, reqId); return true; }
    if (cmd == "runtime_activate") { result = cmdRuntimeActivate(a, reqId); return true; }
    if (cmd == "runtime_install")  { result = cmdRuntimeInstall(a, reqId); return true; }
    if (cmd == "runtime_remove")   { result = cmdRuntimeRemove(a, reqId); return true; }
    if (cmd == "runtime_remove_result") { result = cmdRuntimeRemoveResult(a, reqId); return true; }
    if (cmd == "runtime_refresh")  { result = cmdRuntimeRefresh(a, reqId); return true; }
    if (cmd == "runtime_refresh_result") { result = cmdRuntimeRefreshResult(a, reqId); return true; }
    if (cmd == "runtime_scan_system") { result = cmdRuntimeScanSystem(a, reqId); return true; }
    if (cmd == "runtime_scan_system_result") { result = cmdRuntimeScanSystemResult(a, reqId); return true; }
    if (cmd == "runtime_scan_local")  { result = cmdRuntimeScanLocal(a, reqId); return true; }
    if (cmd == "runtime_scan_local_result") { result = cmdRuntimeScanLocalResult(a, reqId); return true; }
    if (cmd == "runtime_add")      { result = cmdRuntimeAdd(a, reqId); return true; }
    if (cmd == "runtime_cleanup")  { result = cmdRuntimeCleanup(reqId); return true; }
    if (cmd == "runtime_cleanup_result") { result = cmdRuntimeCleanupResult(a, reqId); return true; }
    return false;
}

// 技能域（已装列表 / 卸载 / 搜索 / 安装）。
bool dispatchSkillCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "skill_list")    { result = cmdSkillList(reqId); return true; }
    if (cmd == "skill_remove")  { result = cmdSkillRemove(a, reqId); return true; }
    if (cmd == "skill_search")  { result = cmdSkillSearch(a, reqId); return true; }
    if (cmd == "skill_install") { result = cmdSkillInstall(a, reqId); return true; }
    return false;
}

// 提示/事件日志域（前端提示落库 + 查最近若干条）。
bool dispatchToastCmd(const std::string& cmd, const Value& a, int reqId, std::string& result) {
    if (cmd == "log_toast")      { result = cmdLogToast(a, reqId); return true; }
    if (cmd == "list_toast_log") { result = cmdListToastLog(a, reqId); return true; }
    return false;
}

// 子分发器入口：返回 true = 已处理（result 已填）；false = 该 cmd 不归本分发器。
bool dispatchProjectCmd(const std::string& cmd, CefRefPtr<CefProcessMessage> msg,
                        const std::string& sessionId, int reqId, std::string& result) {
    return dispatchProjectCmdFromArgs(cmd, msg->GetArgumentList()->GetString(2).ToString(),
                                      sessionId, reqId, result);
}

// 子分发器入口（入参已是 JSON 串）：同步路径与后台读线程共用这一份路由。
bool dispatchProjectCmdFromArgs(const std::string& cmd, const std::string& argsJson,
                                const std::string& /*sessionId*/, int reqId, std::string& result) {
    if (!isProjectCmd(cmd)) return false;
    const Value a = argObj(argsJson);
    bool handled = dispatchWorkspaceCmd(cmd, a, reqId, result)
                || dispatchSessionCmd(cmd, a, reqId, result)
                || dispatchQueueCmd(cmd, a, reqId, result)
                || dispatchDesktopCmd(cmd, a, reqId, result)
                || dispatchDownloadCmd(cmd, a, reqId, result)
                || dispatchRuntimeCmd(cmd, a, reqId, result)
                || dispatchSkillCmd(cmd, a, reqId, result)
                || dispatchToastCmd(cmd, a, reqId, result)
                || dispatchModelCmd(cmd, a, reqId, result);
    if (!handled) return false;
    // 🔴 **失败回包统一补定位 ID**（用户 2026-11-01 要求「返回的错误把 ID 都带上」）。
    //    各命令的 errRes 文案只有一句话（"该消息在本会话下不存在"）⇒ 没有 ID 就不知道
    //    是哪个会话的哪条消息 ⇒ 排查只能猜。这里在**分发层**统一注入 ⇒ 所有命令都受益，
    //    不用逐个命令改（改多了必漏）。
    injectErrorIds(result, a, cmd);
    return true;
}

}  // namespace midware
