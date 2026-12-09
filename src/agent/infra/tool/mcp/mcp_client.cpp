// mcp_client.cpp —— MCP stdio 客户端实现
#include "infra/tool/mcp/mcp_client.h"
#include "support/include/support/json_mini.h"
#include "support/text_util.h"
#include "support/warn_log.h"

#include <cstdlib>
#include <sstream>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#else
  #include <unistd.h>
  #include <sys/wait.h>
  #include <fcntl.h>
  #include <cerrno>
#endif

namespace agent {

MCPClient::MCPClient(MCPConfig cfg) : cfg_(std::move(cfg)) {}
MCPClient::MCPClient(std::string server_cmd) { cfg_.server_cmd = std::move(server_cmd); }
MCPClient::~MCPClient() { stop(); }

void MCPClient::setServerCommand(std::string cmd) { cfg_.server_cmd = std::move(cmd); }
void MCPClient::setLogger(std::function<void(const std::string&)> f) { log_ = std::move(f); }
void MCPClient::emit(const std::string& l) const { if (log_) log_(l); }

// ---------------- 底层管道 I/O ----------------

#ifdef _WIN32

bool MCPClient::writeLine(const std::string& s) {
    DWORD n = 0;
    if (!WriteFile(stdinW_, s.data(), (DWORD)s.size(), &n, nullptr)) return false;
    WriteFile(stdinW_, "\n", 1, &n, nullptr);
    return true;
}

std::string MCPClient::readLine() {
    std::string out;
    char ch;
    DWORD n = 0;
    while (ReadFile(stdoutR_, &ch, 1, &n, nullptr) && n == 1) {
        if (ch == '\n') break;
        if (ch != '\r') out += ch;
        if (out.size() > (1u << 22)) break;
    }
    return out;
}

// Windows：建管道 + CreateProcessW。失败路径已把父端句柄收干净。
bool MCPClient::spawnWinServer() {
    HANDLE cInRead = nullptr, cInWrite = nullptr;
    HANDLE cOutRead = nullptr, cOutWrite = nullptr;
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };

    if (!CreatePipe(&cInRead, &cInWrite, &sa, 0) ||
        !CreatePipe(&cOutRead, &cOutWrite, &sa, 0)) {
        emit("[MCP] 创建管道失败");
        if (cInRead) CloseHandle(cInRead);
        if (cInWrite) CloseHandle(cInWrite);
        if (cOutRead) CloseHandle(cOutRead);
        if (cOutWrite) CloseHandle(cOutWrite);
        return false;
    }
    SetHandleInformation(cInWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(cOutRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = cInRead;
    si.hStdOutput = cOutWrite;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    std::wstring wcmd = std::wstring(cfg_.server_cmd.begin(), cfg_.server_cmd.end());
    std::vector<wchar_t> buf(wcmd.begin(), wcmd.end());
    buf.push_back(0);

    PROCESS_INFORMATION pi{};
    const BOOL okc = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                    CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(cInRead);
    CloseHandle(cOutWrite);
    if (!okc) {
        emit("[MCP] 启动子进程失败: " + cfg_.server_cmd);
        CloseHandle(cInWrite);
        CloseHandle(cOutRead);
        return false;
    }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    stdinW_ = cInWrite;
    stdoutR_ = cOutRead;
    running_ = true;
    nextId_ = 1;
    return true;
}

bool MCPClient::start() {
    if (running_) return true;
    if (cfg_.server_cmd.empty()) { emit("[MCP] server 命令为空"); return false; }
    if (!spawnWinServer()) return false;
    return handshakeInit();
}

void MCPClient::stop() {
    if (stdinW_) { CloseHandle(stdinW_); stdinW_ = nullptr; }
    if (stdoutR_) { CloseHandle(stdoutR_); stdoutR_ = nullptr; }
    if (proc_) {
        WaitForSingleObject(proc_, 100);
        DWORD code = 0;
        if (!GetExitCodeProcess(proc_, &code) || code == STILL_ACTIVE)
            TerminateProcess(proc_, 0);
        CloseHandle(proc_);
        proc_ = nullptr;
    }
    running_ = false;
}

#else // POSIX

bool MCPClient::writeLine(const std::string& s) {
    if (!running_) return false;
    ssize_t r = write((int)(intptr_t)stdinW_, s.data(), s.size());
    write((int)(intptr_t)stdinW_, "\n", 1);
    return r == (ssize_t)s.size();
}

std::string MCPClient::readLine() {
    std::string out;
    char ch;
    while (read((int)(intptr_t)stdoutR_, &ch, 1) == 1) {
        if (ch == '\n') break;
        if (ch != '\r') out += ch;
        if (out.size() > (1u << 22)) break;
    }
    return out;
}

// POSIX：pipe + fork + exec。
bool MCPClient::spawnPosixServer() {
    int inPipe[2], outPipe[2];
    if (pipe(inPipe) || pipe(outPipe)) return false;
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        dup2(inPipe[0], 0);
        dup2(outPipe[1], 1);
        close(inPipe[0]); close(inPipe[1]);
        close(outPipe[0]); close(outPipe[1]);
        execlp("/bin/sh", "sh", "-c", cfg_.server_cmd.c_str(), (char*)nullptr);
        _exit(127);
    }
    close(inPipe[0]); close(outPipe[1]);
    stdinW_ = (void*)(intptr_t)inPipe[1];
    stdoutR_ = (void*)(intptr_t)outPipe[0];
    proc_ = (void*)(intptr_t)pid;
    running_ = true;
    nextId_ = 1;
    return true;
}

bool MCPClient::start() {
    if (running_) return true;
    if (cfg_.server_cmd.empty()) { emit("[MCP] server 命令为空"); return false; }
    if (!spawnPosixServer()) return false;
    return handshakeInit();
}

void MCPClient::stop() {
    if (stdinW_) { close((int)(intptr_t)stdinW_); stdinW_ = nullptr; }
    if (stdoutR_) { close((int)(intptr_t)stdoutR_); stdoutR_ = nullptr; }
    if (proc_) {
        int status = 0;
        waitpid((pid_t)(intptr_t)proc_, &status, WNOHANG);
        proc_ = nullptr;
    }
    running_ = false;
}

#endif

// initialize 握手（两岸共用）：发 initialize 请求 → 拿 result → 发 initialized 通知。
bool MCPClient::handshakeInit() {
    json_mini::Value params = json_mini::Value::makeObject();
    params.obj["protocolVersion"] = json_mini::Value::makeString(cfg_.protocol_version);
    json_mini::Value caps = json_mini::Value::makeObject();
    params.obj["capabilities"] = caps;
    json_mini::Value client = json_mini::Value::makeObject();
    client.obj["name"] = json_mini::Value::makeString(cfg_.client_name);
    client.obj["version"] = json_mini::Value::makeString(cfg_.client_version);
    params.obj["clientInfo"] = client;

    const std::string resp = sendRequest("initialize", json_mini::dump(params), 0);
    if (resp.empty()) {
        emit("[MCP] initialize 失败（无响应）");
        stop();
        return false;
    }
    writeLine("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\",\"params\":{}}");
    emit("[MCP] initialize 完成: " + resp);
    return true;
}

// ---------------- JSON-RPC ----------------

std::string MCPClient::sendRequest(const std::string& method,
                                   const std::string& paramsJson, int id) {
    std::ostringstream req;
    req << "{\"jsonrpc\":\"2.0\",\"id\":" << id << ",\"method\":\"" << method
        << "\",\"params\":" << (paramsJson.empty() ? "{}" : paramsJson) << "}";
    emit("[MCP] >> " + req.str());
    if (!writeLine(req.str())) return {};

    int guard = 0;
    while (guard++ < 2000) {
        std::string line = readLine();
        if (line.empty()) {
            return {};
        }
        emit("[MCP] << " + line);
        json_mini::Value v;
        try { v = json_mini::parse(line); }
        catch (...) { memoc::util::logWarn("MCP 响应行非 JSON: " + memoc::util::utf8Truncate(line, 200)); continue; }
        const json_mini::Value* rid = v.get("id");
        if (!rid || rid->type != json_mini::Value::Number ||
            (long long)rid->num != id) continue;
        if (v.get("error")) return {};
        const json_mini::Value* res = v.get("result");
        return res ? json_mini::dump(*res) : "{}";
    }
    return {};
}

std::vector<MCPToolInfo> MCPClient::listTools() {
    std::vector<MCPToolInfo> out;
    std::string res = sendRequest("tools/list", "{}", nextId_++);
    if (res.empty()) return out;
    json_mini::Value v;
    try { v = json_mini::parse(res); }
    catch (...) { memoc::util::logWarn("MCP tools/list 响应非 JSON: " + memoc::util::utf8Truncate(res, 200)); return out; }
    const json_mini::Value* tools = v.get("tools");
    if (!tools || tools->type != json_mini::Value::Arr) return out;
    for (const auto& t : tools->arr) {
        MCPToolInfo info;
        if (const auto* n = t.get("name")) info.name = n->asString();
        if (const auto* d = t.get("description")) info.description = d->asString();
        if (const auto* s = t.get("inputSchema")) info.input_schema = json_mini::dump(*s);
        if (!info.name.empty()) out.push_back(std::move(info));
    }
    return out;
}

MCPCallResult MCPClient::callTool(const std::string& name, const std::string& argsJson) {
    MCPCallResult r;
    json_mini::Value params = json_mini::Value::makeObject();
    params.obj["name"] = json_mini::Value::makeString(name);
    json_mini::Value args;
    try { args = json_mini::parse(argsJson.empty() ? "{}" : argsJson); }
    catch (...) { memoc::util::logWarn("MCP 工具 " + name + " 参数解析失败: " + memoc::util::utf8Truncate(argsJson, 200)); args = json_mini::Value::makeObject(); }
    params.obj["arguments"] = std::move(args);

    std::string res = sendRequest("tools/call", json_mini::dump(params), nextId_++);
    r.raw = res;
    if (res.empty()) { r.error = "tools/call 无响应"; return r; }
    json_mini::Value v;
    try { v = json_mini::parse(res); }
    catch (...) { memoc::util::logWarn("MCP tools/call 响应非 JSON: " + memoc::util::utf8Truncate(res, 200)); r.error = "响应非 JSON"; return r; }
    r.ok = true;
    if (const auto* e = v.get("isError"))
        if (e->type == json_mini::Value::Bool) r.isError = e->b;
    if (const auto* content = v.get("content"))
        if (content->type == json_mini::Value::Arr)
            for (const auto& item : content->arr)
                if (const auto* t = item.get("text"))
                    if (t->type == json_mini::Value::String) { r.text += t->str; r.text += "\n"; }
    return r;
}

}  // namespace agent
