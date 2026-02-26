/**
 * Linux 剪贴板原生实现
 *
 * 使用 X11 Selection 协议同时写入图片数据（image/png）和文件路径（text/uri-list）到系统剪贴板。
 * 写入后剪贴板将同时包含：
 *   - image/png（PNG 格式图片数据，可粘贴到支持图片的应用）
 *   - text/uri-list（文件 URI，可粘贴到文件管理器等）
 *   - x-special/gnome-copied-files（GNOME 文件管理器兼容格式）
 *
 * 原理：
 *   X11 剪贴板是基于"选择"(Selection)机制的，需要一个窗口作为"所有者"，
 *   通过响应 SelectionRequest 事件向请求方提供数据。
 *   本实现创建一个后台线程来持有 CLIPBOARD 选择并响应数据请求。
 *
 * 编译命令：
 *   gcc -shared -fPIC -o libclipboard.so native/clipboard_linux.c -lX11 -lpthread
 */

#ifdef __linux__

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ========== 全局状态 ========== */

/* 剪贴板持有的数据 */
static unsigned char* g_image_data  = NULL;  /* PNG 文件原始字节 */
static size_t         g_image_size  = 0;
static char*          g_uri_list    = NULL;  /* text/uri-list 格式字符串 */
static size_t         g_uri_size    = 0;
static char*          g_gnome_data  = NULL;  /* x-special/gnome-copied-files 格式 */
static size_t         g_gnome_size  = 0;

/* X11 资源 */
static Display* g_display  = NULL;
static Window   g_window   = None;
static Atom     g_clipboard_atom;
static Atom     g_targets_atom;
static Atom     g_image_png_atom;
static Atom     g_uri_list_atom;
static Atom     g_gnome_atom;
static Atom     g_multiple_atom;
static Atom     g_utf8_string_atom;

/* 线程控制 */
static pthread_t     g_thread;
static volatile int  g_running = 0;
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;

/* ========== 工具函数 ========== */

/**
 * 读取文件全部内容到内存
 */
static unsigned char* read_file(const char* path, size_t* out_size) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size <= 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);

    unsigned char* data = (unsigned char*)malloc((size_t)size);
    if (!data) { fclose(f); return NULL; }

    size_t read = fread(data, 1, (size_t)size, f);
    fclose(f);

    if (read != (size_t)size) { free(data); return NULL; }

    *out_size = (size_t)size;
    return data;
}

/**
 * 释放旧的剪贴板数据
 */
static void free_clipboard_data(void) {
    free(g_image_data);  g_image_data = NULL; g_image_size = 0;
    free(g_uri_list);    g_uri_list   = NULL; g_uri_size   = 0;
    free(g_gnome_data);  g_gnome_data = NULL; g_gnome_size = 0;
}

/* ========== X11 Selection 事件处理 ========== */

/**
 * 处理 SelectionRequest 事件：向请求方提供数据
 */
static void handle_selection_request(XSelectionRequestEvent* req) {
    XSelectionEvent resp;
    memset(&resp, 0, sizeof(resp));
    resp.type      = SelectionNotify;
    resp.display   = req->display;
    resp.requestor = req->requestor;
    resp.selection = req->selection;
    resp.target    = req->target;
    resp.property  = req->property != None ? req->property : req->target;
    resp.time      = req->time;

    if (req->target == g_targets_atom) {
        /* 返回支持的目标类型列表 */
        Atom targets[] = {
            g_targets_atom,
            g_image_png_atom,
            g_uri_list_atom,
            g_gnome_atom,
            g_utf8_string_atom
        };
        XChangeProperty(g_display, req->requestor, resp.property,
                        XA_ATOM, 32, PropModeReplace,
                        (unsigned char*)targets,
                        sizeof(targets) / sizeof(targets[0]));

    } else if (req->target == g_image_png_atom && g_image_data) {
        /* 返回 PNG 图片数据 */
        XChangeProperty(g_display, req->requestor, resp.property,
                        g_image_png_atom, 8, PropModeReplace,
                        g_image_data, (int)g_image_size);

    } else if (req->target == g_uri_list_atom && g_uri_list) {
        /* 返回 text/uri-list */
        XChangeProperty(g_display, req->requestor, resp.property,
                        g_uri_list_atom, 8, PropModeReplace,
                        (unsigned char*)g_uri_list, (int)g_uri_size);

    } else if (req->target == g_gnome_atom && g_gnome_data) {
        /* 返回 x-special/gnome-copied-files (GNOME 文件管理器兼容) */
        XChangeProperty(g_display, req->requestor, resp.property,
                        g_gnome_atom, 8, PropModeReplace,
                        (unsigned char*)g_gnome_data, (int)g_gnome_size);

    } else if (req->target == g_utf8_string_atom && g_uri_list) {
        /* 对 UTF8_STRING 请求也返回 URI（作为纯文本回退） */
        XChangeProperty(g_display, req->requestor, resp.property,
                        g_utf8_string_atom, 8, PropModeReplace,
                        (unsigned char*)g_uri_list, (int)g_uri_size);

    } else {
        /* 不支持的目标类型 */
        resp.property = None;
    }

    XSendEvent(g_display, req->requestor, False, 0, (XEvent*)&resp);
    XFlush(g_display);
}

/**
 * 后台线程：持有 CLIPBOARD 选择并响应数据请求
 *
 * X11 的剪贴板机制要求选择"所有者"必须持续运行来响应其他应用的数据请求。
 * 当另一个应用获取剪贴板所有权时，我们会收到 SelectionClear 事件并退出。
 */
static void* clipboard_thread(void* arg) {
    (void)arg;

    while (g_running) {
        /* 处理所有待处理的 X 事件 */
        while (XPending(g_display) > 0) {
            XEvent event;
            XNextEvent(g_display, &event);

            if (event.type == SelectionRequest) {
                pthread_mutex_lock(&g_mutex);
                handle_selection_request(&event.xselectionrequest);
                pthread_mutex_unlock(&g_mutex);

            } else if (event.type == SelectionClear) {
                /* 另一个应用取得了剪贴板所有权，我们可以退出 */
                g_running = 0;
                break;
            }
        }

        if (g_running) {
            usleep(50000); /* 50ms 轮询间隔 */
        }
    }

    return NULL;
}

/* ========== 导出函数 ========== */

/**
 * writeImageFile - 将图片文件同时以图片格式和文件路径格式写入剪贴板
 *
 * @param filepath  图片文件的绝对路径（UTF-8 编码），图片必须是 PNG 格式
 *                  （X11 下直接传递原始文件字节作为 image/png）
 * @return 0 成功, -1 文件读取失败, -2 无法打开 X Display,
 *         -3 无法获取剪贴板所有权, -5 参数无效
 */
int writeImageFile(const char* filepath) {
    if (!filepath || filepath[0] == '\0') return -5;

    /* 检查文件是否存在 */
    if (access(filepath, R_OK) != 0) return -5;

    /* ---- 1. 停止之前的剪贴板线程（如果有） ---- */
    if (g_running) {
        g_running = 0;
        pthread_join(g_thread, NULL);
    }

    pthread_mutex_lock(&g_mutex);

    /* ---- 2. 释放旧数据并读取新数据 ---- */
    free_clipboard_data();

    /* 读取 PNG 图片文件 */
    g_image_data = read_file(filepath, &g_image_size);
    if (!g_image_data) {
        pthread_mutex_unlock(&g_mutex);
        return -1;
    }

    /* 构造 text/uri-list 格式: "file:///absolute/path\r\n" */
    size_t path_len = strlen(filepath);
    g_uri_size = 7 + path_len + 2;  /* "file://" + path + "\r\n" */
    g_uri_list = (char*)malloc(g_uri_size + 1);
    if (g_uri_list) {
        snprintf(g_uri_list, g_uri_size + 1, "file://%s\r\n", filepath);
    }

    /* 构造 x-special/gnome-copied-files 格式: "copy\nfile:///path" */
    g_gnome_size = 5 + 7 + path_len;  /* "copy\n" + "file://" + path */
    g_gnome_data = (char*)malloc(g_gnome_size + 1);
    if (g_gnome_data) {
        snprintf(g_gnome_data, g_gnome_size + 1, "copy\nfile://%s", filepath);
    }

    pthread_mutex_unlock(&g_mutex);

    /* ---- 3. 初始化 X11 ---- */
    if (!g_display) {
        g_display = XOpenDisplay(NULL);
        if (!g_display) return -2;
    }

    /* 初始化 Atom（可重复调用，Xlib 会缓存） */
    g_clipboard_atom  = XInternAtom(g_display, "CLIPBOARD", False);
    g_targets_atom    = XInternAtom(g_display, "TARGETS", False);
    g_image_png_atom  = XInternAtom(g_display, "image/png", False);
    g_uri_list_atom   = XInternAtom(g_display, "text/uri-list", False);
    g_gnome_atom      = XInternAtom(g_display, "x-special/gnome-copied-files", False);
    g_multiple_atom   = XInternAtom(g_display, "MULTIPLE", False);
    g_utf8_string_atom = XInternAtom(g_display, "UTF8_STRING", False);

    /* 创建一个不可见的辅助窗口 */
    if (g_window == None) {
        g_window = XCreateSimpleWindow(
            g_display,
            DefaultRootWindow(g_display),
            0, 0, 1, 1,  /* 1x1 像素 */
            0, 0, 0
        );
    }

    /* ---- 4. 获取 CLIPBOARD 选择所有权 ---- */
    XSetSelectionOwner(g_display, g_clipboard_atom, g_window, CurrentTime);
    XFlush(g_display);

    if (XGetSelectionOwner(g_display, g_clipboard_atom) != g_window) {
        return -3;
    }

    /* ---- 5. 启动后台线程处理 Selection 请求 ---- */
    g_running = 1;
    if (pthread_create(&g_thread, NULL, clipboard_thread, NULL) != 0) {
        g_running = 0;
        return -3;
    }

    return 0;
}

#endif /* __linux__ */
