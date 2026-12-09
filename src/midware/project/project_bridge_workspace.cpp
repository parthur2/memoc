// project_bridge_workspace.cpp —— workspace / project 域：工作区与项目的增删改查、统计、目录与文件选择对话框。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/registry_store.h"
#include "../config/agent_config.h"
#include "../_util/text_truncate.h"
#include "../config/ui_config.h"
#include "../exec/desktop_shell.h"  // M9：窗口标题更新（与窗口层解耦的 sink）
#include "../config/session_store.h"  // M11：sweep_now 保留期清扫
#include "../config/provider_store.h" // 模型供应商 / 端点 / 模型库门面（存 registry.db）
#include "../uipc/model_cmd.h"         // 模型管理 12 条命令的**唯一词表**（命令名 / 字段名 / reason）
#include "model_url.h"                 // modelsEndpointOf：聊天端点 → models 端点（纯函数）
#include "support/http_client.h"       // llm_fetch_models 的 GET
#include "support/path_util.h"
#include "support/text_util.h"

#include "support/json_mini.h"   // 真源路径（不走 build/shim 副本，避免同 TU 双份定义）

#include <cmath>
#include <chrono>    // llm_test_chat 的耗时（elapsed_ms）
#include <cstdint>   // intptr_t（ShellExecuteW 的返回值判据）
#include <cstdlib>
#include <algorithm> // std::sort（cmdListDir 排序目录在前 → 字典序）
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>            // ShellExecuteW
#include <shlobj.h>              // pick_folder：IFileDialog / SHCreateItemFromParsingName
#endif

namespace midware {

// list_projects —— Z0 Rail 的首屏数据：工作区 + 项目 + 每项目会话 + 已打开工作集。
// openSessionIds 恒返回 []：契约③明写「已打开工作集**不持久化**」，窗口存活期内由前端自己

// 维护；库里没有、也不该有这个概念。这里回空数组是**正确**的，不是缺数据。
std::string cmdListProjects(int reqId) {
    Value o = obj();
    const auto wss = registry_store::listWorkspaces();
    std::vector<Value> wsRows;
    for (const auto& w : wss) wsRows.push_back(wsVal(w));
    Value activeWs = Value::makeNull();
    long long activeWsId = 0;
    {
        const long long act = Store::instance().activeWorkspace();
        if (act > 0) { activeWsId = act; activeWs = num(act); }
        else if (!wss.empty()) { activeWsId = wss.front().workspace_id; activeWs = num(activeWsId); }
    }

    // 按当前工作区取项目：传 0 会走 WHERE workspace_id=0 → 恒空，首屏没有项目可选。
    const auto projs = registry_store::listProjects(activeWsId);

    Value byProj = obj();
    std::vector<Value> projRows;
    for (const auto& p : projs) {
        projRows.push_back(projVal(p));
        std::vector<Value> sessRows;
        for (const auto& s : registry_store::listSessions(p.project_id))
            sessRows.push_back(sessVal(s));
        byProj.obj[std::to_string(p.project_id)] = arrOf(sessRows);
    }

    {
        std::vector<Value> inboxRows;
        for (const auto& s : registry_store::listSessions(0))
            inboxRows.push_back(sessVal(s));
        byProj.obj["0"] = arrOf(inboxRows);
    }

    o.obj["workspaces"]        = arrOf(wsRows);
    o.obj["activeWorkspaceId"] = activeWs;
    o.obj["projects"]          = arrOf(projRows);
    o.obj["sessionsByProject"] = std::move(byProj);
    o.obj["openSessionIds"]    = arrOf({});
    return okRes(std::move(o), reqId);
}

// list_workspaces
std::string cmdListWorkspaces(int reqId) {
    std::vector<Value> rows;
    for (const auto& w : registry_store::listWorkspaces()) rows.push_back(wsVal(w));
    Value o = obj();
    o.obj["workspaces"] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// add_workspace { name }
std::string cmdAddWorkspace(const Value& a, int reqId) {
    const std::string name = getStr(a, "name");
    if (name.empty()) return errRes("add_workspace: 缺 name", reqId);
    registry_store::WorkspaceInfo w;
    std::string e;
    if (!registry_store::addWorkspace(name, &w, &e)) return errRes(e.empty() ? "add_workspace 失败" : e, reqId);
    Value o = obj();
    o.obj["workspace"] = wsVal(w);
    return okRes(std::move(o), reqId);
}

// rename_workspace { workspace_id, name }
std::string cmdRenameWorkspace(const Value& a, int reqId) {
    const long long id = getLL(a, "workspace_id");
    const std::string name = getStr(a, "name");
    if (id <= 0 || name.empty()) return errRes("rename_workspace: 缺 workspace_id / name", reqId);
    if (!registry_store::renameWorkspace(id, name)) return errRes("rename_workspace 失败", reqId);
    Value o = obj();
    o.obj["workspace_id"] = num(id);
    o.obj["name"] = str(name);
    return okRes(std::move(o), reqId);
}

// delete_workspace { workspace_id } —— 业务态用 reason 回（前端按 reason 弹不同提示）。
std::string cmdDeleteWorkspace(const Value& a, int reqId) {
    const long long id = getLL(a, "workspace_id");
    if (id <= 0) return errRes("delete_workspace: 缺 workspace_id", reqId);
    long long pc = 0;
    std::string e;
    switch (registry_store::deleteWorkspace(id, &pc, &e)) {
        case registry_store::DeleteWsResult::Ok: {
            Value o = obj();
            o.obj["workspace_id"] = num(id);
            return okRes(std::move(o), reqId);
        }
        case registry_store::DeleteWsResult::DefaultWorkspace:
            return errRes("默认工作区不可删除", reqId, "default_workspace");
        case registry_store::DeleteWsResult::NotFound:
            return errRes("工作区不存在", reqId, "not_found");
        case registry_store::DeleteWsResult::NotEmpty: {
            std::string msg = "工作区还有 " + std::to_string(pc) + " 个项目，请先移出或删除";
            Value o = obj();
            o.obj["ok"] = boolean(false);
            o.obj["msg"] = str(msg);
            o.obj["reason"] = str("not_empty");
            o.obj["project_count"] = num(pc);
            return res(std::move(o), reqId);
        }
        case registry_store::DeleteWsResult::Error:
            break;
    }
    return errRes(e.empty() ? "delete_workspace 失败" : e, reqId);
}

// add_project { path, display_name, workspace_id } —— workspace_id 空/缺省 → 默认工作区。
std::string cmdAddProject(const Value& a, int reqId) {
    const std::string path = getStr(a, "path");
    if (path.empty()) return errRes("add_project: 缺 path", reqId);
    const std::string name = getStr(a, "display_name");
    const long long ws = getLL(a, "workspace_id");
    registry_store::ProjectInfo p;
    std::string e;
    if (!registry_store::addProject(ws, path, name, &p, &e))
        return errRes(e.empty() ? "add_project 失败" : e, reqId);
    Value o = obj();
    o.obj["project"] = projVal(p);
    return okRes(std::move(o), reqId);
}

// rename_project { project_id, name } —— ★ 只动 display_name（见文件头语义裁定）。
std::string cmdRenameProject(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    const std::string name = getStr(a, "name");
    if (id <= 0 || name.empty()) return errRes("rename_project: 缺 project_id / name", reqId);
    if (!registry_store::renameProject(id, name)) return errRes("rename_project 失败", reqId);
    Value o = obj();
    o.obj["project_id"] = num(id);
    o.obj["display_name"] = str(name);
    return okRes(std::move(o), reqId);
}

// move_project { project_id, workspace_id } —— ★ 不搬目录、不动 path、不自动切工作区。
std::string cmdMoveProject(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    const long long ws = getLL(a, "workspace_id");
    if (id <= 0 || ws <= 0) return errRes("move_project: 缺 project_id / workspace_id", reqId);
    if (!registry_store::moveProject(id, ws)) return errRes("move_project 失败", reqId);
    Value o = obj();
    o.obj["project_id"] = num(id);
    o.obj["workspace_id"] = num(ws);
    return okRes(std::move(o), reqId);
}

// delete_project { project_id } —— 硬删：登记行 + <root>\<wsId>\<id>\ 目录（目录进 .trash）。
// 目录被占用（聊天 worker 句柄）时**不再整单失败** —— 删行/清库已成功即回 ok，
//   warning 字段带回「数据目录留待手动清理」提示（前端 toast 展示）。
std::string cmdDeleteProject(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    if (id <= 0) return errRes("delete_project: 缺 project_id", reqId);
    std::string e, warning;
    if (!registry_store::deleteProject(id, &e, &warning))
        return errRes(e.empty() ? "delete_project 失败" : e, reqId);
    Value o = obj();
    o.obj["project_id"] = num(id);
    if (!warning.empty()) o.obj["warning"] = str(warning);
    return okRes(std::move(o), reqId);
}

// reveal_project { project_id } —— 在资源管理器中打开**项目源目录**。
// missing=1（registry.missing，路径已不存在）→ 不调 ShellExecute，回 reason:'missing'。
std::string cmdRevealProject(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    if (id <= 0) return errRes("reveal_project: 缺 project_id", reqId);
    std::string path;
    bool missing = false;
    if (!registry_store::projectPathForReveal(id, &path, &missing))
        return errRes("项目不存在", reqId, "not_found");
    if (missing) return errRes("项目路径已不存在", reqId, "missing");
#ifdef _WIN32
    HINSTANCE h = ShellExecuteW(nullptr, L"open", memoc::util::utf8ToWide(path).c_str(),
                                nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(h) <= 32)
        return errRes("打开资源管理器失败", reqId, "shell_failed");
#else
    return errRes("reveal_project 在当前平台未实现", reqId, "unsupported");
#endif
    Value o = obj();
    o.obj["project_id"] = num(id);
    o.obj["path"] = str(path);
    return okRes(std::move(o), reqId);
}

#ifdef _WIN32
// 取对话框结果路径（IShellItem → 文件系统路径）。
std::string readPickedPath(IFileDialog* dlg) {
    IShellItem* item = nullptr;
    if (FAILED(dlg->GetResult(&item)) || item == nullptr) return "";
    std::string picked;
    PWSTR w = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &w)) && w) {
        picked = memoc::util::wideToUtf8(w);
        CoTaskMemFree(w);
    }
    item->Release();
    return picked;
}

// 建目录选择对话框并套上标题 / 起始目录。nullptr = 创建失败，*errCode 已填。
IFileDialog* makeFolderDialog(const Value& a, const char** errCode) {
    IFileDialog* dlg = nullptr;
    const HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_IFileDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || dlg == nullptr) { *errCode = "dialog_failed"; return nullptr; }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    const std::string title = getStr(a, "title");
    if (!title.empty()) dlg->SetTitle(memoc::util::utf8ToWide(title).c_str());
    const std::string initial = getStr(a, "initial_dir");
    if (!initial.empty()) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(memoc::util::utf8ToWide(initial).c_str(),
                                                  nullptr, IID_PPV_ARGS(&it))) && it) {
            dlg->SetFolder(it);
            it->Release();
        }
    }
    return dlg;
}
#endif

// pick_folder { title?, initial_dir? } —— 弹**原生目录选择对话框**（IFileDialog + FOS_PICKFOLDERS）。
// 命令在 CEF UI 线程同步执行：模态对话框自泵消息循环，弹窗期间主循环停摆 = 模态语义，符合预期。
// 用户取消 → { ok:true, path:"" }（取消**不是错误**，前端静默收场，不 Toast）。
std::string cmdPickFolder(const Value& a, int reqId) {
#ifdef _WIN32
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (hrCo == RPC_E_CHANGED_MODE)
        return errRes("pick_folder: 当前线程 COM 模式不允许弹对话框", reqId, "com_mode");
    const char* errCode = "dialog_failed";
    IFileDialog* dlg = makeFolderDialog(a, &errCode);
    if (dlg == nullptr) {
        if (hrCo == S_OK) CoUninitialize();
        return errRes("pick_folder: 创建目录对话框失败", reqId, errCode);
    }
    std::string picked;
    if (dlg->Show(nullptr) == S_OK) picked = readPickedPath(dlg);
    dlg->Release();
    if (hrCo == S_OK) CoUninitialize();
    Value o = obj();
    o.obj["path"] = str(picked);
    return okRes(std::move(o), reqId);
#else
    (void)a;
    return errRes("pick_folder 在当前平台未实现", reqId, "unsupported");
#endif
}

// pick_images { title? } / pick_files { title? }
// —— 弹**原生文件选择对话框**（IFileDialog 多选）。两条命令只差扩展名过滤器：
//    · pick_images ⇒ 图片（桌面端 vision 的路径来源）；
//    · pick_files  ⇒ 文本/代码优先、末项全文件兜底（Composer 附件用）。
// 🔴 为什么附件也要走原生对话框：原版 CEF 的 File 对象没有 .path（Composer.jsx 头注释登记
//    过这条环境事实）⇒ 拖入/`<input type=file>` 拿到的文件**没有绝对路径**，会话草稿只能存
//    文件名、重启后无从恢复内容。走对话框拿真路径后，附件与图片一样可按路径重读并持久化。
// 用户取消 → { ok:true, paths:[] }（与 pick_folder 的「取消不是错误」同口径）。
#ifdef _WIN32
// 扩展名过滤器（COMDLG_FILTERSPEC 宽字符；末项必须是全文件兜底）。
static void applyFileTypeFilter(IFileOpenDialog* dlg, bool images) {
    const COMDLG_FILTERSPEC kImgSpecs[] = {
        {L"图片 (jpg/png/webp/gif/bmp)", L"*.jpg;*.jpeg;*.png;*.webp;*.gif;*.bmp"},
        {L"所有文件 (*.*)", L"*.*"},
    };
    const COMDLG_FILTERSPEC kFileSpecs[] = {
        {L"文本与代码", L"*.txt;*.md;*.json;*.yaml;*.yml;*.log;*.csv;*.xml;*.ini;*.toml;"
                        L"*.c;*.h;*.cpp;*.hpp;*.js;*.jsx;*.ts;*.tsx;*.py;*.rs;*.go;*.java;"
                        L"*.sql;*.ps1;*.bat;*.sh;*.html;*.css;*.scss"},
        {L"所有文件 (*.*)", L"*.*"},
    };
    if (images) dlg->SetFileTypes(ARRAYSIZE(kImgSpecs), kImgSpecs);
    else        dlg->SetFileTypes(ARRAYSIZE(kFileSpecs), kFileSpecs);
    dlg->SetFileTypeIndex(1);
}

// 多选结果走 IShellItemArray（GetResults 在派生接口上，IFileDialog 基接口只有单选的 GetResult）。
static void collectPickedItems(IFileOpenDialog* dlg, std::vector<std::string>& picked) {
    IShellItemArray* items = nullptr;
    if (FAILED(dlg->GetResults(&items)) || !items) return;
    DWORD n = 0;
    items->GetCount(&n);
    for (DWORD i = 0; i < n; ++i) {
        IShellItem* it = nullptr;
        if (FAILED(items->GetItemAt(i, &it)) || !it) continue;
        PWSTR w = nullptr;
        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &w)) && w) {
            picked.push_back(memoc::util::wideToUtf8(w));
            CoTaskMemFree(w);
        }
        it->Release();
    }
    items->Release();
}

// 弹原生多选对话框。返回 false = COM 模式 / 创建失败（errMsg 已填）；用户取消 → paths 为空。
static bool runOpenDialog(bool images, const std::string& title,
                          std::vector<std::string>& paths, std::string& errMsg,
                          const char*& errCode) {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (hrCo == RPC_E_CHANGED_MODE) {
        errMsg  = "当前线程 COM 模式不允许弹对话框";
        errCode = "com_mode";
        return false;
    }
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || !dlg) {
        if (hrCo == S_OK) CoUninitialize();
        errMsg  = "创建文件对话框失败";
        errCode = "dialog_failed";
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT);
    applyFileTypeFilter(dlg, images);
    if (!title.empty()) dlg->SetTitle(memoc::util::utf8ToWide(title).c_str());
    if (dlg->Show(nullptr) == S_OK) collectPickedItems(dlg, paths);
    dlg->Release();
    if (hrCo == S_OK) CoUninitialize();
    return true;
}

// pick_files 额外回 files[{path,name,size}]：附件 chip 要显示文件名与大小，且这两个值写进会话草稿
// （conversationlist.config.$.composer.attachments）后要跨会话活下来。
// pick_images 不用（图片 chip 只显示文件名，从路径里切即可），保持原回包形状不变。
static Value makePickedFiles(const std::vector<std::string>& paths) {
    Value files = Value::makeArray();
    for (const auto& p : paths) {
        std::error_code ec;
        const std::filesystem::path fp = memoc::util::utf8Path(p);
        const auto sz = std::filesystem::file_size(fp, ec);
        const auto u8 = fp.filename().u8string();
        Value f = obj();
        f.obj["path"] = str(p);
        f.obj["name"] = str(std::string(reinterpret_cast<const char*>(u8.data()), u8.size()));
        f.obj["size"] = num(ec ? 0 : static_cast<double>(sz));
        files.arr.push_back(std::move(f));
    }
    return files;
}
#endif

std::string pickFilesDialog(const Value& a, int reqId, bool images) {
    const char* cmd = images ? "pick_images" : "pick_files";
#ifdef _WIN32
    std::vector<std::string> picked;
    std::string errMsg;
    const char* errCode = "dialog_failed";
    if (!runOpenDialog(images, getStr(a, "title"), picked, errMsg, errCode))
        return errRes(std::string(cmd) + ": " + errMsg, reqId, errCode);
    Value o = obj();
    Value arr = Value::makeArray();
    for (const auto& p : picked) arr.arr.push_back(str(p));
    o.obj["paths"] = std::move(arr);
    if (!images) o.obj["files"] = makePickedFiles(picked);
    return okRes(std::move(o), reqId);
#else
    (void)a;
    return errRes(std::string(cmd) + " 在当前平台未实现", reqId, "unsupported");
#endif
}

std::string cmdPickImages(const Value& a, int reqId) { return pickFilesDialog(a, reqId, true); }
std::string cmdPickFiles(const Value& a, int reqId)  { return pickFilesDialog(a, reqId, false); }

// project_stats { project_id } —— 删项目确认框用。
std::string cmdProjectStats(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    if (id <= 0) return errRes("project_stats: 缺 project_id", reqId);
    long long n_sess = 0, n_msg = 0, bytes = 0;
    std::string e;
    if (!registry_store::projectStats(id, &n_sess, &n_msg, &bytes, &e))
        return errRes(e.empty() ? "project_stats 失败" : e, reqId);
    Value o = obj();
    o.obj["project_id"] = num(id);
    o.obj["sessions"] = num(n_sess);
    o.obj["messages"] = num(n_msg);
    o.obj["bytes"] = num(bytes);
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    o.obj["sizeMb"] = Value::makeNumber(std::floor(mb * 10.0 + 0.5) / 10.0);
    o.obj["dbPath"] = str(registry_store::projectDbPathOf(id));
    return okRes(std::move(o), reqId);
}

}  // namespace midware
