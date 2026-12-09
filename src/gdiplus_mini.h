// gdiplus_mini.h —— GDI+ 声明的最小手工提取版，main.cpp 与 ui.cpp 共用；链接 -lgdiplus。
#pragma once
#include <windows.h>

typedef unsigned long GpARGB;
struct GpGraphics; struct GpBrush; struct GpSolidFill;
struct GpFont; struct GpFontFamily; struct GpStringFormat;
struct GpBitmap; struct GpPath; struct GpPen;
struct GpRectF { float X, Y, Width, Height; };

struct GdiplusStartupInput_ {
    UINT32 GdiplusVersion;
    void*  DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    void*  SuppressExternalCodecs;
};
extern "C" int WINAPI GdiplusStartup(ULONG_PTR* token,
                                     const GdiplusStartupInput_* in, void* out);
extern "C" void WINAPI GdiplusShutdown(ULONG_PTR token);
extern "C" int WINAPI GdipCreateFromHDC(HDC hdc, GpGraphics** graphics);
extern "C" int WINAPI GdipDeleteGraphics(GpGraphics* graphics);
extern "C" int WINAPI GdipCreateSolidFill(GpARGB color, GpSolidFill** brush);
extern "C" int WINAPI GdipDeleteBrush(void* brush);
extern "C" int WINAPI GdipFillRectangleI(GpGraphics* g, void* brush,
                                         int x, int y, int w, int h);
extern "C" int WINAPI GdipDrawString(GpGraphics* g, const wchar_t* text, int len,
                                     GpFont* font, const GpRectF* rect,
                                     const GpStringFormat* fmt, void* brush);
extern "C" int WINAPI GdipCreateFontFamilyFromName(const wchar_t* name,
                                     const void* fontCollection,
                                     GpFontFamily** family);
extern "C" int WINAPI GdipCreateFont(const GpFontFamily* family, float emSize,
                                     int style, int unit, GpFont** font);
extern "C" int WINAPI GdipDeleteFontFamily(GpFontFamily* family);
extern "C" int WINAPI GdipDeleteFont(GpFont* font);
// GdipSetCompositingMode 设置合成模式：mode 为 1 表示 SourceCopy。
extern "C" int WINAPI GdipSetCompositingMode(GpGraphics* g, int mode);
extern "C" int WINAPI GdipSetTextRenderingHint(GpGraphics* g, int hint);
extern "C" int WINAPI GdipSetSmoothingMode(GpGraphics* g, int mode);
extern "C" int WINAPI GdipCreatePath(int fillMode, void** path);
extern "C" int WINAPI GdipAddPathArc(void* path, float x, float y, float w,
                                     float h, float start, float sweep);
extern "C" int WINAPI GdipClosePathFigure(void* path);
extern "C" int WINAPI GdipDeletePath(void* path);
extern "C" int WINAPI GdipFillPath(GpGraphics* g, void* brush, void* path);
extern "C" int WINAPI GdipFillEllipseI(GpGraphics* g, void* brush,
                                       int x, int y, int w, int h);
extern "C" int WINAPI GdipCreateStringFormat(int attr, unsigned short lang,
                                             GpStringFormat** fmt);
extern "C" int WINAPI GdipSetStringFormatAlign(GpStringFormat* fmt, int align);
extern "C" int WINAPI GdipSetStringFormatLineAlign(GpStringFormat* fmt, int align);
extern "C" int WINAPI GdipDeleteStringFormat(GpStringFormat* fmt);
extern "C" int WINAPI GdipSetStringFormatFlags(GpStringFormat* fmt, int flags);
extern "C" int WINAPI GdipResetClip(GpGraphics* g);

// 常用常量
const int MY_PIXFMT_32ARGB        = 0x26200A;
const int MY_SM_ANTIALIAS         = 4;
const int MY_THR_ANTIALIAS        = 4;
const int MY_UNIT_PIXEL           = 2;
const int MY_COMPOSITING_COPY     = 1;
const int MY_ALIGN_CENTER         = 1;
const int MY_ALIGN_LEFT           = 0;
const int MY_ALIGN_BASELINE       = 2;
const int MY_FILLMODE_ALTERNATE   = 0;
