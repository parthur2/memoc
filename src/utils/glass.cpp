// utils/glass.cpp — DWM 毛玻璃实现
#include "glass.h"
#include "procgroup_util.h"

// 老 MinGW 头文件缺 22H2 新增常量/声明，手动声明
struct DwmMargins { int cxLeftWidth, cxRightWidth, cyTopHeight, cyBottomHeight; };
extern "C" HRESULT WINAPI DwmSetWindowAttribute(HWND hwnd, DWORD attr,
                                                const void* value, DWORD size);
extern "C" HRESULT WINAPI DwmExtendFrameIntoClientArea(HWND hwnd,
                                                       const DwmMargins* margins);

#define MY_DWMWA_USE_IMMERSIVE_DARK_MODE 20
#define MY_DWMWA_SYSTEMBACKDROP_TYPE     38
#define MY_DWMWA_WINDOW_CORNER_PREFERENCE 33   // Win11 22H2+：窗口圆角偏好
#define MY_DWMSBT_NONE              1
#define MY_DWMSBT_MAINWINDOW        2
#define MY_DWMSBT_TRANSIENTWINDOW   3

namespace glass {

static bool g_enabled = false;

bool IsSystemDark() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes"
                      L"\\Personalize", 0, KEY_READ, &k) != 0) return false;
    DWORD v = 1, size = sizeof(v);
    RegQueryValueExW(k, L"AppsUseLightTheme", NULL, NULL, (LPBYTE)&v, &size);
    RegCloseKey(k);
    return v == 0;
}

void Apply(HWND hwnd, int material, bool dark) {
    BOOL d = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, MY_DWMWA_USE_IMMERSIVE_DARK_MODE, &d, sizeof(d));

    DwmMargins m = material >= 2 ? DwmMargins{ -1, -1, -1, -1 }
                                 : DwmMargins{ 0, 0, 0, 0 };
    DwmExtendFrameIntoClientArea(hwnd, &m);

    int bt = (material == MATERIAL_MICA)    ? MY_DWMSBT_MAINWINDOW
           : (material == MATERIAL_ACRYLIC) ? MY_DWMSBT_TRANSIENTWINDOW
                                           : MY_DWMSBT_NONE;
    HRESULT hr = DwmSetWindowAttribute(hwnd, MY_DWMWA_SYSTEMBACKDROP_TYPE,
                                       &bt, sizeof(bt));
    g_enabled = (material >= 2) && (hr == 0);
    LogW(L"[gui] ApplyGlass material=%d hrBd=0x%08X glassOk=%d dark=%d",
         material, hr, g_enabled ? 1 : 0, dark ? 1 : 0);
    InvalidateRect(hwnd, NULL, TRUE);
}

void ApplyAcrylic(HWND hwnd, bool dark) {
    BOOL d = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, MY_DWMWA_USE_IMMERSIVE_DARK_MODE, &d, sizeof(d));
    DwmMargins m = { -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(hwnd, &m);
    int bt = MY_DWMSBT_TRANSIENTWINDOW;
    DwmSetWindowAttribute(hwnd, MY_DWMWA_SYSTEMBACKDROP_TYPE, &bt, sizeof(bt));
}

// 窗口圆角：DWM 在合成阶段按偏好把整窗（含 CEF 子窗）裁成圆角 ⇒ 角上透出桌面。
// Win10 无此属性 ⇒ DwmSetWindowAttribute 返回失败 ⇒ 保持直角（静默降级）。
bool ApplyCorner(HWND hwnd, int mode) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    int v = mode;
    HRESULT hr = DwmSetWindowAttribute(hwnd, MY_DWMWA_WINDOW_CORNER_PREFERENCE, &v, sizeof(v));
    const bool ok = SUCCEEDED(hr);
    LogW(L"[gui] ApplyCorner mode=%d hr=0x%08X ok=%d", mode, (unsigned long)hr, ok ? 1 : 0);
    return ok;
}

bool IsEnabled() { return g_enabled; }

} // namespace glass
