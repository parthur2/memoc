// utils/paint.h — 双缓冲绘制：内存位图画完一次性贴屏，消除闪烁
#pragma once
#include <windows.h>

// 双缓冲绘制上下文：UiBeginBufferedPaint 填好内存 DC，画完交 UiEndBufferedPaint 贴屏并清理。
struct UiPaintBuffer {
    PAINTSTRUCT ps;
    HDC         memDC;
    HBITMAP     memBmp;
    HBITMAP     oldBmp;
    RECT        rc;
};

// 开始双缓冲：返回内存 DC（已填黑底=DWM 透明键）；hwnd 为窗口，buf 为绘制上下文。
HDC UiBeginBufferedPaint(HWND hwnd, UiPaintBuffer* buf);

// 结束双缓冲：BitBlt 到屏幕并清理资源；hwnd 为窗口，buf 为绘制上下文。
void UiEndBufferedPaint(HWND hwnd, UiPaintBuffer* buf);
