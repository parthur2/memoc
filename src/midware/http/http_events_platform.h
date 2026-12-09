// http_events_platform.h —— http_events 两个 TU 共用的平台头 + 日志前向声明
// 🔴 http_events 两个 TU 都必须最先 include 本头（winsock1/2 顺序陷阱）。
#pragma once

#ifdef _WIN32
  #ifndef _WINSOCKAPI_
    #define _WINSOCKAPI_   /* Prevent inclusion of winsock.h in windows.h */
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0601
  #endif
  #include <windows.h>
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib, "ws2_32.lib")
  using socklen_t = int;
  // _beginthreadex 由 <process.h> 声明；MSVC <thread> 内部需要该符号。
  #include <process.h>
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <sys/select.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <netinet/tcp.h>   // TCP_NODELAY
  #include <unistd.h>
  #include <fcntl.h>
  #include <signal.h>
#endif

#include <string>

// midware 命名空间下的日志 / JSON 取值：前向声明，避免拉 midware.h → CEF → windows.h
namespace midware {
void Log(const char* fmt, ...);
void WriteErrorLog(const char* fmt, ...);
std::string JsonGet(const std::string& j, const std::string& key);
} // namespace midware
