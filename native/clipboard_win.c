/**
 * Windows 剪贴板原生实现
 *
 * 使用 Win32 Clipboard API + GDI+ Flat API 同时写入图片数据和文件路径到系统剪贴板。
 * 写入后剪贴板将同时包含：
 *   - CF_DIB（设备无关位图，可粘贴到支持图片的应用）
 *   - CF_HDROP（文件拖放格式，可粘贴到文件管理器等，等效 text/uri-list）
 *
 * 兼容性：Windows 7+（GDI+ 1.0 自 Windows XP SP1 起内置）
 *
 * 编译命令（MSVC）：
 *   cl /LD /utf-8 clipboard_win.c /Fe:clipboard.dll
 *      user32.lib kernel32.lib gdi32.lib shell32.lib ole32.lib gdiplus.lib
 *
 * 编译命令（MinGW）：
 *   gcc -shared -o clipboard.dll clipboard_win.c
 *      -lgdiplus -luser32 -lkernel32 -lgdi32 -lshell32 -lole32
 */

#ifdef _WIN32

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <shlobj.h>
#include <string.h>
#include <stdlib.h>

/* ========== GDI+ Flat API 声明 ========== */
/* 避免引入 C++ 头文件，手动声明需要的 GDI+ Flat API 函数 */

typedef int GpStatus;
typedef void GpImage;
typedef void GpBitmap;

typedef struct {
    UINT32 GdiplusVersion;
    void*  DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    BOOL   SuppressExternalCodecs;
} GdiplusStartupInput;

typedef ULONG_PTR GdiplusToken;

/* 从 gdiplus.dll 导入的函数 */
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")

extern GpStatus __stdcall GdiplusStartup(GdiplusToken*, const GdiplusStartupInput*, void*);
extern void     __stdcall GdiplusShutdown(GdiplusToken);
extern GpStatus __stdcall GdipCreateBitmapFromFile(const WCHAR*, GpBitmap**);
extern GpStatus __stdcall GdipCreateHBITMAPFromBitmap(GpBitmap*, HBITMAP*, DWORD);
extern GpStatus __stdcall GdipDisposeImage(GpImage*);

/* ========== 导出宏 ========== */
#define EXPORT __declspec(dllexport)

/**
 * writeImageFile - 将图片文件同时以图片格式和文件路径格式写入剪贴板
 *
 * @param filepath  图片文件的绝对路径（UTF-8 编码）
 * @return 0 成功, -1 GDI+ 初始化失败, -2 图片加载失败,
 *         -3 位图转换失败, -4 打开剪贴板失败, -5 参数无效
 */
EXPORT int writeImageFile(const char* filepath) {
    if (!filepath || filepath[0] == '\0') return -5;

    /* UTF-8 → UTF-16 转换 */
    int wlen = MultiByteToWideChar(CP_UTF8, 0, filepath, -1, NULL, 0);
    if (wlen <= 0) return -5;

    WCHAR* wpath = (WCHAR*)malloc(wlen * sizeof(WCHAR));
    if (!wpath) return -5;
    MultiByteToWideChar(CP_UTF8, 0, filepath, -1, wpath, wlen);

    /* 检查文件是否存在 */
    DWORD attrs = GetFileAttributesW(wpath);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        free(wpath);
        return -5;
    }

    /* ---- 1. 初始化 GDI+ ---- */
    GdiplusStartupInput input = { 1, NULL, FALSE, FALSE };
    GdiplusToken token = 0;
    if (GdiplusStartup(&token, &input, NULL) != 0) {
        free(wpath);
        return -1;
    }

    /* ---- 2. 用 GDI+ 加载图片（支持 PNG/JPEG/BMP/GIF/TIFF 等） ---- */
    GpBitmap* gpBitmap = NULL;
    if (GdipCreateBitmapFromFile(wpath, &gpBitmap) != 0 || !gpBitmap) {
        GdiplusShutdown(token);
        free(wpath);
        return -2;
    }

    /* ---- 3. 转换为 HBITMAP ---- */
    HBITMAP hBitmap = NULL;
    /* 背景色使用白色 (0xFFFFFFFF)，PNG 透明区域将填充为白色 */
    if (GdipCreateHBITMAPFromBitmap(gpBitmap, &hBitmap, 0xFFFFFFFF) != 0 || !hBitmap) {
        GdipDisposeImage(gpBitmap);
        GdiplusShutdown(token);
        free(wpath);
        return -3;
    }
    GdipDisposeImage(gpBitmap);

    /* ---- 4. 打开剪贴板 ---- */
    if (!OpenClipboard(NULL)) {
        DeleteObject(hBitmap);
        GdiplusShutdown(token);
        free(wpath);
        return -4;
    }
    EmptyClipboard();

    /* ---- 5. 写入 CF_HDROP（文件路径 - 对应 text/uri-list） ---- */
    {
        /* DROPFILES 结构: header + 宽字符文件路径 + 双空终止 */
        size_t dropSize = sizeof(DROPFILES) + (wlen + 1) * sizeof(WCHAR);
        HGLOBAL hDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, dropSize);
        if (hDrop) {
            DROPFILES* df = (DROPFILES*)GlobalLock(hDrop);
            if (df) {
                df->pFiles = sizeof(DROPFILES);
                df->fWide  = TRUE;
                df->pt.x   = 0;
                df->pt.y   = 0;
                df->fNC    = FALSE;
                /* 复制文件路径（含 null 终止符） */
                memcpy((BYTE*)df + sizeof(DROPFILES), wpath, wlen * sizeof(WCHAR));
                /* 额外的 null 终止符（双 null 结尾标识列表结束） */
                memset((BYTE*)df + sizeof(DROPFILES) + wlen * sizeof(WCHAR), 0, sizeof(WCHAR));
                GlobalUnlock(hDrop);
                SetClipboardData(CF_HDROP, hDrop);
            } else {
                GlobalFree(hDrop);
            }
        }
    }

    /* ---- 6. 写入 CF_DIB（设备无关位图） ---- */
    {
        BITMAP bm;
        GetObject(hBitmap, sizeof(bm), &bm);

        BITMAPINFOHEADER bi;
        memset(&bi, 0, sizeof(bi));
        bi.biSize        = sizeof(BITMAPINFOHEADER);
        bi.biWidth       = bm.bmWidth;
        bi.biHeight      = bm.bmHeight;
        bi.biPlanes      = 1;
        bi.biBitCount    = 32;
        bi.biCompression = BI_RGB;
        bi.biSizeImage   = (DWORD)(bm.bmWidth * bm.bmHeight * 4);

        size_t dibSize = sizeof(BITMAPINFOHEADER) + bi.biSizeImage;
        HGLOBAL hDIB = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, dibSize);
        if (hDIB) {
            void* pDIB = GlobalLock(hDIB);
            if (pDIB) {
                memcpy(pDIB, &bi, sizeof(BITMAPINFOHEADER));

                HDC hDC = GetDC(NULL);
                GetDIBits(hDC, hBitmap, 0, (UINT)bm.bmHeight,
                          (BYTE*)pDIB + sizeof(BITMAPINFOHEADER),
                          (BITMAPINFO*)pDIB, DIB_RGB_COLORS);
                ReleaseDC(NULL, hDC);

                GlobalUnlock(hDIB);
                SetClipboardData(CF_DIB, hDIB);
            } else {
                GlobalFree(hDIB);
            }
        }
    }

    /* ---- 7. 清理 ---- */
    CloseClipboard();
    DeleteObject(hBitmap);
    GdiplusShutdown(token);
    free(wpath);

    return 0;
}

#endif /* _WIN32 */
