// utils/glass.h — DWM 毛玻璃公共函数（Win11 Acrylic/Mica）
#pragma once
#include <windows.h>

namespace glass {

// DWM 材质值
const int MATERIAL_NONE    = 1;  // 关闭
const int MATERIAL_MICA    = 2;  // Mica
const int MATERIAL_ACRYLIC = 3;  // 亚克力（默认）

// 窗口圆角模式（Win11 DWM 的 DWMWA_WINDOW_CORNER_PREFERENCE）。
const int CORNER_DEFAULT = 0;  // 跟随系统默认
const int CORNER_NONE    = 1;  // 直角
const int CORNER_ROUND   = 2;  // 圆角（系统 8px @100% DPI，半径由系统定死，不可自定义）
const int CORNER_SMALL   = 3;  // 小圆角（4px @100% DPI）

// 读系统"应用使用浅色主题"，返回 true=深色模式
bool IsSystemDark();

// 应用毛玻璃效果到指定窗口
//   material: MATERIAL_NONE / MATERIAL_MICA / MATERIAL_ACRYLIC
//   dark:     是否深色标题栏
void Apply(HWND hwnd, int material, bool dark);

// 应用窗口圆角（Win11 22H2+ 的 DWM 裁剪，整窗含子窗一起被裁 ⇒ 角上透出桌面）。
//   mode: CORNER_DEFAULT / CORNER_NONE / CORNER_ROUND / CORNER_SMALL
// 返回 false = 当前系统不支持（Win10 属性调用失败）⇒ 窗口保持直角，不报错不崩。
// 🔴 只对顶层无边框窗有效（自绘标题栏那种：WS_POPUP|WS_THICKFRAME + WM_NCCALCSIZE→0）。
bool ApplyCorner(HWND hwnd, int mode);

// 只应用 Acrylic（Sample 窗口用，不需要材质切换）；hwnd 为窗口，dark 为是否深色标题栏。
void ApplyAcrylic(HWND hwnd, bool dark);

// 毛玻璃是否真正生效（material>=2 且 DWM 返回成功）
bool IsEnabled();

} // namespace glass
