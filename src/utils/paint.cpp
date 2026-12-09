// utils/paint.cpp — 双缓冲实现
#include "paint.h"

HDC UiBeginBufferedPaint(HWND hwnd, UiPaintBuffer* buf) {
    buf->ps.hdc = BeginPaint(hwnd, &buf->ps);
    GetClientRect(hwnd, &buf->rc);
    int w = buf->rc.right - buf->rc.left;
    int h = buf->rc.bottom - buf->rc.top;
    buf->memDC = CreateCompatibleDC(buf->ps.hdc);
    buf->memBmp = CreateCompatibleBitmap(buf->ps.hdc, w, h);
    buf->oldBmp = (HBITMAP)SelectObject(buf->memDC, buf->memBmp);
    FillRect(buf->memDC, &buf->rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
    return buf->memDC;
}

void UiEndBufferedPaint(HWND hwnd, UiPaintBuffer* buf) {
    BitBlt(buf->ps.hdc, 0, 0,
           buf->rc.right - buf->rc.left, buf->rc.bottom - buf->rc.top,
           buf->memDC, 0, 0, SRCCOPY);
    SelectObject(buf->memDC, buf->oldBmp);
    DeleteObject(buf->memBmp);
    DeleteDC(buf->memDC);
    EndPaint(hwnd, &buf->ps);
}
