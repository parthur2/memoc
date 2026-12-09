// project_bridge_async.h —— 重读命令的后台化通道：DB 读 + JSON 拼装挪到后台线程池。
#pragma once

#include "include/cef_frame.h"

#include <string>

namespace midware {

// 这条命令是否走「后台读」通道（只读 + 数据量随历史增长 ⇒ 会卡 UI 线程）。
bool IsAsyncReadCmd(const std::string& cmd);

// 把一条重读命令丢进后台池；回包由后台线程跑完后自己投回 UI 线程（这里不回包）。
bool DispatchAsyncRead(const std::string& cmd, const std::string& argsJson,
                       const std::string& sessionId, int reqId, CefRefPtr<CefFrame> frame);

}  // namespace midware
