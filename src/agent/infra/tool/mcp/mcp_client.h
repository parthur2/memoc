// mcp_client.h —— MCP（Model Context Protocol）stdio 客户端
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace agent {

// tools/list 返回的单个工具描述
struct MCPToolInfo {
    std::string name;          // 工具名
    std::string description;   // 描述
    std::string input_schema;  // inputSchema 原始 JSON（可能为空）
};

// tools/call 的结果
struct MCPCallResult {
    bool ok = false;           // 网络/协议层是否成功
    bool isError = false;      // MCP 工具执行是否报错（result.isError）
    std::string text;          // 拼接的 content 文本（type:text）
    std::string raw;           // 原始响应 JSON
    std::string error;         // ok==false 时的错误说明
};

// MCP 客户端配置（构造传入，避免写死在代码里）
struct MCPConfig {
    std::string server_cmd;           // 要 spawn 的 MCP server 命令行
    std::string protocol_version = "2024-11-05";  // MCP 协议版本
    std::string client_name = "agent-mcp";
    std::string client_version = "0.1";
};

// MCP stdio 客户端。单线程使用；一次只处理一个在途请求（请求-响应一一匹配）。
class MCPClient {
public:
    MCPClient() = default;
    explicit MCPClient(MCPConfig cfg);
    // 便捷构造：仅指定 server 命令。
    explicit MCPClient(std::string server_cmd);

    ~MCPClient();

    MCPClient(const MCPClient&) = delete;
    MCPClient& operator=(const MCPClient&) = delete;

    // 覆盖要 spawn 的 MCP server 命令行。例如：
    //   "mcp_server"                                    （模块正式 MCP server）
    //   "npx -y @modelcontextprotocol/server-filesystem D:/x"（任意 stdio MCP server）
    void setServerCommand(std::string cmd);

    void setLogger(std::function<void(const std::string&)> f);

    // 启动子进程 + initialize 握手；失败返回 false。
    bool start();
    std::vector<MCPToolInfo> listTools();
    // argsJson 为参数对象 JSON。
    MCPCallResult callTool(const std::string& name,
                           const std::string& argsJson);
    // 终止子进程（析构也会调用）。
    void stop();
    bool running() const { return running_; }

private:
    std::string sendRequest(const std::string& method,
                            const std::string& paramsJson, int id);
    bool writeLine(const std::string& s);
    // 阻塞读一行：返回 '\n' 前的内容，不含换行符。
    std::string readLine();

    // 启动子进程的三段（两岸各只编译一个，调用点也在同一 #ifdef 内）。
    // Windows：建管道 + CreateProcessW。
    bool spawnWinServer();
    // POSIX：pipe + fork + exec。
    bool spawnPosixServer();
    // 两岸共用：initialize 请求 + initialized 通知。
    bool handshakeInit();

    MCPConfig cfg_;
    std::function<void(const std::string&)> log_;

    void* proc_ = nullptr;              // HANDLE / pid
    void* stdinW_ = nullptr;            // 子进程 stdin 写端
    void* stdoutR_ = nullptr;           // 子进程 stdout 读端
    bool running_ = false;
    int nextId_ = 1;

    void emit(const std::string& l) const;
};

}  // namespace agent
