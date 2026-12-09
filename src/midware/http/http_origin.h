// midware/http_origin.h —— 本地事件服务器（WS 通道）的 Origin 白名单 / 握手令牌 / query 取参
#pragma once

#include <string>

namespace midware {

// Origin 白名单：缺失 / "null" / "file://"（桌面端 UI 从 file:// 载入）/ 回环 http:<ownPort>。
// 🔴 file:// 必须放行：Chromium 对 file:// 页面的 WS 握手发的是 Origin: file://（不是 "null"），
//    不放行 ⇒ 服务端 403 ⇒ 前端永远连不上（实测，见 test/scripts/verify_ws_multi_session.py）。
bool originAllowed(const std::string& origin, int ownPort);

// 进程级握手令牌（WS 主通道用）：随机 32 位十六进制串，每次进程启动重新生成。
// 用途：WS 通道默认开启，本机任意 file:// 页面都能扫到端口 ⇒ 用令牌当「能力凭证」，
//      只有拿到令牌（前端经 event_server_info 拿）才允许建立 WS 连接。
std::string makeHandshakeToken();

// 从 query（形如 a=1&b=2）里取参数值；没有该参数返回 false。
bool queryParam(const std::string& query, const std::string& key, std::string& out);

} // namespace midware
