// cef_min_linux.cpp — 最小 CEF Linux(GTK) 窗口验证程序
// 目的：验证 CEF Linux 编译/链接/运行(Xvfb) 工具链 + GTK SetAsChild 窗口集成方式。
// 这是 memoc 窗口层跨平台化的实证基石。
#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <cstdio>
#include <cstdlib>
#include <string>

class MiniApp : public CefApp, public CefBrowserProcessHandler {
public:
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
    IMPLEMENT_REFCOUNTING(MiniApp);
};

class MiniClient : public CefClient, public CefLifeSpanHandler {
public:
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    virtual void OnBeforeClose(CefRefPtr<CefBrowser>) override { gtk_main_quit(); }
    IMPLEMENT_REFCOUNTING(MiniClient);
};

static GtkWidget* g_window = NULL;
static CefRefPtr<MiniClient> g_client;

int main(int argc, char* argv[]) {
    // 必须在 gtk_init 之前调用，避免 GTK locale 警告
    gtk_disable_setlocale();
    gtk_init(&argc, &argv);
    CefMainArgs args(argc, argv);
    CefRefPtr<MiniApp> app(new MiniApp());
    void* sandbox = NULL;
    CefSettings settings;
    settings.no_sandbox = true;
    CefString(&settings.root_cache_path).FromASCII("/tmp/cef_min_cache");
    const char* cefdir = getenv("CEFDIR");
    if (cefdir) {
        CefString(&settings.resources_dir_path).FromASCII((std::string(cefdir) + "/Resources").c_str());
        CefString(&settings.locales_dir_path).FromASCII((std::string(cefdir) + "/Resources/locales").c_str());
    }
    if (!CefInitialize(args, settings, app, sandbox)) { printf("CefInitialize failed\n"); return 1; }

    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(g_window), 900, 700);
    gtk_window_set_title(GTK_WINDOW(g_window), "CEF Linux 最小窗口");
    g_signal_connect(G_OBJECT(g_window), "destroy", G_CALLBACK(gtk_main_quit), NULL);
    gtk_widget_show(g_window);

    // CEF Linux SetAsChild 需要 X11 Window(XID)，不是 GtkWidget*：
    // 先 realize 拿到 GdkWindow，再取 XID。
    gtk_widget_realize(g_window);
    GdkWindow* gdkw = gtk_widget_get_window(g_window);
    CefWindowInfo info;
    info.SetAsChild((CefWindowHandle)GDK_WINDOW_XID(gdkw), CefRect(0, 0, 900, 700));
    CefBrowserSettings bs;
    g_client = new MiniClient();
    CefString url = CefString(
        "data:text/html,<html><body style='background:#f0f0f0;font-family:sans-serif'>"
        "<h1>Hello CEF Linux</h1><p>Xvfb virtual display OK</p></body></html>");
    CefBrowserHost::CreateBrowser(info, g_client.get(), url, bs, nullptr, nullptr);
    gtk_main();
    CefShutdown();
    printf("CEF Linux exit ok\n");
    return 0;
}
