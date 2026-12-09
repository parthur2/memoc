// window/webview_d70_hook.cpp —— D70 进程内消息记录仪（WH_CALLWNDPROCRET）。
// 只记低频高价值消息（激活链 / 非客户区点击 / 系统移动循环）到 cef_app.log；观测闭环后可整段摘除。
#include "webview_window_internal.h"

#ifdef _WIN32

#include "../midware/_util/midware.h"

namespace webviewwin::detail {
namespace {

// 白名单刻意不含 NCHITTEST / NCMOUSEMOVE / WINDOWPOSCHANGING —— 每次鼠标移动都发，会刷爆日志。
const char* D70MsgName(UINT m) {
    switch (m) {
        case 0x0006: return "WM_ACTIVATE";
        case 0x0007: return "WM_SETFOCUS";
        case 0x0008: return "WM_KILLFOCUS";
        case 0x001C: return "WM_ACTIVATEAPP";
        case 0x0021: return "WM_MOUSEACTIVATE";
        case 0x0086: return "WM_NCACTIVATE";
        case 0x00A1: return "WM_NCLBUTTONDOWN";
        case 0x00A2: return "WM_NCLBUTTONUP";
        case 0x0112: return "WM_SYSCOMMAND";
        case 0x0215: return "WM_CAPTURECHANGED";
        case 0x0231: return "WM_ENTERMOVESIZE";
        case 0x0232: return "WM_EXITMOVESIZE";
        case 0x0201: return "WM_LBUTTONDOWN";
        default: return nullptr;
    }
}

LRESULT CALLBACK D70Procret(int code, WPARAM w, LPARAM l) {
    static thread_local bool busy = false;
    if (code == HC_ACTION && l && !busy) {
        const CWPRETSTRUCT* cs = reinterpret_cast<const CWPRETSTRUCT*>(l);
        const char* nm = D70MsgName(cs->message);
        if (nm) {
            busy = true;
            midware::Log("[msg] tgt=%p %s(0x%04X) wp=0x%llX lp=0x%llX ret=0x%llX",
                         (void*)cs->hwnd, nm, (unsigned)cs->message,
                         (unsigned long long)cs->wParam,
                         (unsigned long long)cs->lParam,
                         (unsigned long long)cs->lResult);
            busy = false;
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

}  // namespace

// hMod=NULL 只能配具体线程 id（hMod=NULL + dwThreadId=0 非法）；UI 线程即本线程，挂它就够。
// 失败时回退「EXE 模块 + 进程级」（部分 Windows 版本允许同进程 EXE 作模块）。
bool installD70Hook() {
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROCRET, D70Procret, NULL, GetCurrentThreadId());
    if (!hook) hook = SetWindowsHookExW(WH_CALLWNDPROCRET, D70Procret, GetModuleHandleW(NULL), 0);
    midware::Log("[msg] hook=%p", (void*)hook);
    return hook != nullptr;
}

}  // namespace webviewwin::detail

#endif  // _WIN32
