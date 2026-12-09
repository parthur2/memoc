// web_browser_host.cpp —— 内置浏览器宿主实现：独立 CEF client + 每 tab 一个原生子窗口 + 事件回推。
#include "web_browser_host.h"
#include "webview_window.h"

#include "../midware/_util/midware.h"
#include "../midware/_util/web_browser_registry.h"
#include "../midware/exec/web_browser_sink.h"
#include "include/cef_display_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_request_handler.h"

#include <chrono>

#ifdef _WIN32
#include <windows.h>
#else
#include <gdk/gdkx.h>
#include <gtk/gtk.h>
#include <X11/Xlib.h>
#endif

namespace webviewwin {
namespace {

// JSON 字符串转义（url / title 可能带引号与反斜杠）。
std::string jsonEscape(const std::string& s) {
    std::string r;
    r.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"' || c == '\\') { r += '\\'; r += c; }
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else r += c;
    }
    return r;
}

// 能在内置浏览器里显示的协议白名单。
// 🔴 其它协议（mailto: / tel: / 自定义协议）会被 Chromium 交给**系统程序**处理 ⇒ 逃出程序 ⇒ 拦下。
bool isDisplayableScheme(const std::string& url) {
    static const std::vector<std::string> kOk = {
        "http://", "https://", "file://", "about:", "data:",
        "blob:", "chrome://", "devtools://", "view-source:", "javascript:"};
    for (const auto& p : kOk) {
        if (url.compare(0, p.size(), p) == 0) return true;
    }
    return false;
}

// 「另开标签」的 disposition：这些都要改在内置浏览器里新开 tab（别落到系统浏览器）。
bool isNewTabDisposition(int d) {
    switch (d) {
        case CEF_WOD_SINGLETON_TAB:
        case CEF_WOD_NEW_FOREGROUND_TAB:
        case CEF_WOD_NEW_BACKGROUND_TAB:
        case CEF_WOD_NEW_POPUP:
        case CEF_WOD_NEW_WINDOW:
        case CEF_WOD_OFF_THE_RECORD:
        case CEF_WOD_SWITCH_TO_TAB:
        case CEF_WOD_NEW_PICTURE_IN_PICTURE:
            return true;
        default:
            return false;
    }
}

// 相对地址 → 绝对地址（按打开者的页面地址补全）；本来就是绝对的 ⇒ 原样返回。
std::string resolveAgainstBase(const std::string& url, const std::string& base) {
    const std::string u = url;
    if (u.empty()) return "";
    if (u.find("://") != std::string::npos) return u;
    if (u.compare(0, 5, "about:") == 0 || u.compare(0, 5, "data:") == 0 ||
        u.compare(0, 5, "blob:") == 0 || u.compare(0, 4, "file") == 0) return u;
    const size_t p = base.find("://");
    if (p == std::string::npos) return u;
    const size_t q = base.find('/', p + 3);
    const std::string origin = (q == std::string::npos) ? base : base.substr(0, q);
    if (u[0] == '/') return origin + u;
    return origin + "/" + u;
}

// 内置浏览器专用 client：与主窗 g_client 分离 ⇒ 主窗的单 browser 语义不受影响。
// 🔴 本 client 负责把「网页里的另开链接」全部留在程序内（见 OnBeforePopup / OnOpenURLFromTab）。
class WebBrowserClient : public CefClient,
                         public CefLifeSpanHandler,
                         public CefLoadHandler,
                         public CefDisplayHandler,
                         public CefRequestHandler {
public:
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
        // 登记 browser id ⇒ render 侧不向它注入 window.cppBridge（外部网页不得调 memoc 命令）。
        midware::RegisterWebBrowserId((int)browser->GetIdentifier());
        WebBrowserHost::instance().onBrowserCreated(browser);
    }

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
        midware::UnregisterWebBrowserId((int)browser->GetIdentifier());
        WebBrowserHost::instance().onBrowserClosed((int)browser->GetIdentifier());
    }

    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool is_loading,
                              bool can_go_back, bool can_go_forward) override {
        WebBrowserHost::instance().onLoadingState((int)browser->GetIdentifier(), is_loading,
                                                   can_go_back, can_go_forward);
    }

    void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, const CefString& url) override {
        WebBrowserHost::instance().onAddressChanged((int)browser->GetIdentifier(), url.ToString());
    }

    void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override {
        WebBrowserHost::instance().onTitleChanged((int)browser->GetIdentifier(), title.ToString());
    }

    // 弹窗（target=_blank / window.open）：**取消** CEF 的原生弹窗，改在内置浏览器里新开 tab。
    // 🔴 不取消的话，Alloy 风格的默认行为会把地址交给**系统默认浏览器** ⇒ 链接逃出程序。
    bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
                       const CefString& target_url, const CefString& target_frame_name,
                       cef_window_open_disposition_t target_disposition, bool user_gesture,
                       const CefPopupFeatures& popupFeatures, CefWindowInfo& windowInfo,
                       CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
                       CefRefPtr<CefDictionaryValue>& extra_info,
                       bool* no_javascript_access) override {
        takeNewTab(browser, target_url.ToString(), kSrcPopup);
        return true;
    }

    // 中键 / Ctrl+点击等「另开标签」导航：同样接管，绝不落到系统浏览器。
    bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          const CefString& target_url,
                          cef_window_open_disposition_t target_disposition,
                          bool user_gesture) override {
        if (!isNewTabDisposition((int)target_disposition)) return false;
        takeNewTab(browser, target_url.ToString(), kSrcOpenUrl);
        return true;
    }

    // 只放行能在内置浏览器里显示的协议 ⇒ mailto:/tel:/自定义协议不会被系统程序接管。
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefRequest> request, bool user_gesture,
                        bool is_redirect) override {
        if (!frame || !frame->IsMain()) return false;
        const std::string url = request ? request->GetURL().ToString() : std::string();
        if (isDisplayableScheme(url)) return false;
        return true;
    }

    IMPLEMENT_REFCOUNTING(WebBrowserClient);

private:
    // 接管「另开一个」：在内置浏览器里新开 tab。
    // 🔴 同一次点击可能先后触发 OnBeforePopup 与 OnOpenURLFromTab ⇒ 跨来源去重，别开两个 tab。
    void takeNewTab(CefRefPtr<CefBrowser> browser, const std::string& url, int source) {
        const std::string base = (browser && browser->GetMainFrame())
            ? browser->GetMainFrame()->GetURL().ToString() : std::string();
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (url == last_url_ && source != last_source_ && now - last_ms_ < 800) return;
        last_url_ = url;
        last_source_ = source;
        last_ms_ = now;
        WebBrowserHost::instance().onNewTabRequest(url, base);
    }

    static const int kSrcPopup = 1;      // 来自 OnBeforePopup
    static const int kSrcOpenUrl = 2;    // 来自 OnOpenURLFromTab
    std::string last_url_;
    int last_source_ = -1;
    long long last_ms_ = 0;
};

// 从命令参数 JSON 里取字符串字段（含 \" \\ \n 转义还原）。
std::string argStr(const std::string& args, const std::string& key) {
    const std::string pat = "\"" + key + "\":";
    size_t p = args.find(pat);
    if (p == std::string::npos) return "";
    p += pat.size();
    while (p < args.size() && isspace((unsigned char)args[p])) ++p;
    if (p >= args.size() || args[p] != '"') return "";
    const size_t end = args.find('"', p + 1);
    if (end == std::string::npos) return "";
    std::string out;
    for (size_t i = p + 1; i < end; ++i) {
        if (args[i] == '\\' && i + 1 < end) {
            ++i;
            if (args[i] == 'n') out += '\n';
            else if (args[i] == 't') out += '\t';
            else if (args[i] == 'r') out += '\r';
            else if (args[i] == 'u') { if (i + 4 < end) i += 4; }
            else out += args[i];
            continue;
        }
        out += args[i];
    }
    return out;
}

// 从命令参数 JSON 里取数字字段（缺失返回默认值）。
long long argNum(const std::string& args, const std::string& key, long long def) {
    const std::string pat = "\"" + key + "\":";
    size_t p = args.find(pat);
    if (p == std::string::npos) return def;
    p += pat.size();
    while (p < args.size() && isspace((unsigned char)args[p])) ++p;
    return atoll(args.c_str() + p);
}

// 从命令参数 JSON 里取逗号分隔的整数列表（键 "ids"，值形如 "3,7,9"）。
std::vector<int> argIds(const std::string& args, const std::string& key) {
    std::vector<int> out;
    const std::string raw = argStr(args, key);
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t comma = raw.find(',', pos);
        const std::string one = raw.substr(pos, comma == std::string::npos ? std::string::npos
                                                                            : comma - pos);
        if (!one.empty()) out.push_back(atoi(one.c_str()));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

} // namespace

WebBrowserHost& WebBrowserHost::instance() {
    static WebBrowserHost h;
    return h;
}

// ---- tab 查找 ----

WebTab* WebBrowserHost::activeTab() {
    return active_ ? tabs_.find(active_) : nullptr;
}

// ---- 打开 / 切换 / 关闭 ----

// 新建一个网址 tab（浏览器是异步创建的 ⇒ 进创建队列等 OnAfterCreated 配对）。
// 🔴 前端给的**正数** id 原样沿用；前端没给（网页里的链接弹出来的）⇒ 用负数号段，不与正数撞。
// 🔴 上限 kMaxTabs：超了直接拒（页签条最多排两行 ⇒ 再多就挤没了，用户 2026-11-01 口径）。
int WebBrowserHost::createTab(int tab_id, const std::string& url, bool from_link, std::string* err) {
    if (tabs_.liveCount() >= static_cast<size_t>(kMaxTabs)) {
        if (err) *err = "标签页已达上限（" + std::to_string(kMaxTabs) + " 个）";
        return 0;
    }
    const int id = tab_id > 0 ? tab_id : next_id_--;
    WebTab* t = tabs_.find(id);
    if (!t) {
        t = tabs_.create(id);
    } else if (t->state == WebTabState::kClosing) {
        // 前端把刚关掉的 id 又用回来了 ⇒ 复用这条「正在关闭」的条目（gen++ ⇒ 旧 browser 的回调认得出上一代）。
        t = tabs_.reviveClosing(id);
    } else {
        if (err) *err = "tab id 已被占用";
        return 0;
    }
    if (!t) {
        if (err) *err = "tab id 已被占用";
        return 0;
    }
    t->url = url;
    t->from_link = from_link;
    tabs_.pushPending(id, t->gen);
    CefWindowInfo info;
    info.SetAsChild(MainWindowHandle(), CefRect(rect_[0], rect_[1], rect_[2], rect_[3]));
    CefBrowserSettings bs;
    bs.background_color = 0x00000000;
    if (!client_) client_ = new WebBrowserClient();
    const std::string start = url.empty() ? std::string("about:blank") : url;
    if (!CefBrowserHost::CreateBrowser(info, client_, CefString(start), bs, nullptr, nullptr)) {
        tabs_.erase(id);
        tabs_.dropPendingLast(id);
        if (err) *err = "CreateBrowser 失败";
        return 0;
    }
    active_ = id;
    showOnly(active_);
    return id;
}

int WebBrowserHost::open(int tab_id, const std::string& url, int x, int y, int w, int h,
                         std::string* err) {
    WebTab* t = tab_id ? tabs_.find(tab_id) : nullptr;
    if (t) {
        active_ = t->id;
        setRect(x, y, w, h);
        showOnly(active_);
        const int ok = load(t->id, url, err) ? t->id : 0;
        pushTabsEvent();
        return ok;
    }
    // 先落位：createTab 用当前矩形建原生窗口。
    setRect(x, y, w, h);
    const int id = createTab(tab_id, url, false, err);
    if (id) pushTabsEvent();
    return id;
}

bool WebBrowserHost::switchTab(int tab_id, std::string* err) {
    WebTab* t = tabs_.find(tab_id);
    if (!t) {
        if (err) *err = "tab 不存在";
        return false;
    }
    active_ = tab_id;
    showOnly(active_);
    pushTabsEvent();
    return true;
}

bool WebBrowserHost::closeTab(int tab_id, int next_active) {
    WebTab* t = tabs_.find(tab_id);
    if (!t) return false;
    CefRefPtr<CefBrowser> browser = t->browser;
    // 先隐藏再销毁：tabs_ 里摘掉后 showOnly 够不着它 ⇒ 不显式隐藏会闪一下孤儿窗口。
    if (browser && browser->IsValid()) {
        CefWindowHandle h = browser->GetHost()->GetWindowHandle();
#ifdef _WIN32
        if (h) ::ShowWindow((HWND)h, SW_HIDE);
#endif
    }
    if (t->state == WebTabState::kCreating) {
        // 🔴 browser 还在异步创建 ⇒ 现在无从销毁 ⇒ 条目留着、只置 Closing；
        //    等 OnAfterCreated 回调时认出「主人已关」⇒ 立刻 CloseBrowser（否则成没人管的孤儿窗口）。
        tabs_.markClosing(tab_id);
    } else {
        tabs_.erase(tab_id);
        if (browser && browser->IsValid()) browser->GetHost()->CloseBrowser(true);
    }
    if (active_ == tab_id) {
        // 激活项由前端算好（next_active）⇒ 后端跟随，别自己挑（挑的规则和前端不一致会错位）。
        // 🔴 负数 id 也要**精确**认（后端自开的 tab 是负数号段）—— 早前把负数当「后端自己挑」
        //    ⇒ 激活到了 map 顺序里的任意一个 tab ⇒ 用户看到的是别的页面（甚至空白）。
        // 兜底只在「前端给的那个 tab 真不存在」时才用（前后端状态不同步时别留空白）。
        active_ = 0;
        if (next_active != 0) {
            active_ = tabs_.find(next_active) ? next_active : tabs_.firstLiveId();
        }
    }
    showOnly(active_);
    pushTabsEvent();
    return true;
}

// ---- 加载 / 导航 ----

bool WebBrowserHost::load(int tab_id, const std::string& url, std::string* err) {
    WebTab* t = tab_id ? tabs_.find(tab_id) : activeTab();
    if (!t) {
        if (err) *err = "没有可用的 tab";
        return false;
    }
    if (!t->browser || !t->browser->IsValid()) {
        // 浏览器还在异步创建 ⇒ 先把地址存着，创建完再加载（否则新 tab 的首个地址会丢）。
        t->pending_url = url;
        t->url = url;
        return true;
    }
    t->browser->GetMainFrame()->LoadURL(CefString(url));
    t->url = url;
    emitNavEvent(*t);
    return true;
}

bool WebBrowserHost::nav(int tab_id, const std::string& action, std::string* err) {
    WebTab* t = tab_id ? tabs_.find(tab_id) : activeTab();
    if (!t) {
        if (err) *err = "没有可用的 tab";
        return false;
    }
    if (t->browser && t->browser->IsValid()) {
        // CEF 154：导航方法在 CefBrowser 上（GoBack / GoForward / Reload），不在 CefFrame。
        if (action == "back") t->browser->GoBack();
        else if (action == "forward") t->browser->GoForward();
        else if (action == "reload") t->browser->Reload();
    }
    emitNavEvent(*t);
    return true;
}

// ---- 落位 / 显隐 ----

void WebBrowserHost::setRect(int x, int y, int w, int h) {
    rect_[0] = x; rect_[1] = y; rect_[2] = w; rect_[3] = h;
    has_rect_ = true;
    tabs_.forEach([this](WebTab& t) { applyRect(t); });
    showOnly(active_);
}

void WebBrowserHost::applyRect(WebTab& t) {
    if (!t.browser || !t.browser->IsValid() || !has_rect_) return;
    // 矩形没变就不动窗口：前端 250ms 轮询上报，每次都 SetWindowPos 会白白惊动窗口。
    if (t.applied[0] == rect_[0] && t.applied[1] == rect_[1] &&
        t.applied[2] == rect_[2] && t.applied[3] == rect_[3]) {
        return;
    }
    CefWindowHandle h = t.browser->GetHost()->GetWindowHandle();
    if (!h) return;
#ifdef _WIN32
    // 排在主 browser **之上**：hWndInsertAfter = 主 browser 句柄（Z 序更高）。
    ::SetWindowPos((HWND)h, (HWND)MainBrowserHandle(), rect_[0], rect_[1], rect_[2], rect_[3],
                   SWP_NOACTIVATE);
#else
    // CEF 无 SetBounds；X11 下直接移动/改尺寸并抬到主 browser 之上（对应 Windows 的 z 序）。
    ::Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
    if (dpy) {
        XMoveResizeWindow(dpy, (::Window)h, rect_[0], rect_[1], (unsigned)rect_[2],
                          (unsigned)rect_[3]);
        XRaiseWindow(dpy, (::Window)h);
        XFlush(dpy);
    }
#endif
    t.applied[0] = rect_[0]; t.applied[1] = rect_[1];
    t.applied[2] = rect_[2]; t.applied[3] = rect_[3];
    t.browser->GetHost()->WasResized();
}

void WebBrowserHost::invalidateRect(WebTab& t) {
    t.applied[0] = t.applied[1] = t.applied[2] = t.applied[3] = -1;
}

void WebBrowserHost::showOnly(int tab_id) {
    tabs_.forEach([tab_id](WebTab& t) {
        if (!t.browser || !t.browser->IsValid()) return;
        CefWindowHandle h = t.browser->GetHost()->GetWindowHandle();
        if (!h) return;
#ifdef _WIN32
        ::ShowWindow((HWND)h, (t.id == tab_id) ? SW_SHOWNA : SW_HIDE);
#endif
    });
}

void WebBrowserHost::hide() {
    tabs_.forEach([this](WebTab& t) {
        if (!t.browser || !t.browser->IsValid()) return;
        CefWindowHandle h = t.browser->GetHost()->GetWindowHandle();
#ifdef _WIN32
        if (h) ::ShowWindow((HWND)h, SW_HIDE);
#endif
        // 隐藏后作废已落位矩形：下次上报同一矩形也要重新 SetWindowPos（否则窗口唤不回来）。
        invalidateRect(t);
    });
}

// ---- CEF 生命周期回调 ----

void WebBrowserHost::onBrowserCreated(CefRefPtr<CefBrowser> browser) {
    const int browser_id = (int)browser->GetIdentifier();
    WebTabPending pend;
    if (!tabs_.popPending(&pend)) {
        // 🔴 没人认领的 browser ⇒ 立刻销毁（否则它成了没人管的原生窗口 + 常驻渲染进程 ⇒ 内存不落）。
        browser->GetHost()->CloseBrowser(true);
        return;
    }
    const WebTabAdopt how = tabs_.decide(pend.tab_id, pend.gen);
    if (how != WebTabAdopt::kAdopt) {
        // 主人已关 / 主人没了 / 这是上一代 ⇒ 立刻销毁，别让它盖到别人的 tab 上。
        browser->GetHost()->CloseBrowser(true);
        tabs_.finishClosed(pend.tab_id, pend.gen);
        return;
    }
    WebTab* t = tabs_.find(pend.tab_id);
    if (!t) return;
    t->browser = browser;
    tabs_.adopt(pend.tab_id, pend.gen, browser_id);
    applyRect(*t);
    // 浏览器创建前排队的地址（新建时地址已交给 CreateBrowser，这里只处理后补的）。
    if (!t->pending_url.empty()) {
        const std::string u = t->pending_url;
        t->pending_url.clear();
        browser->GetMainFrame()->LoadURL(CefString(u));
        t->url = u;
    }
    showOnly(active_);
    emitNavEvent(*t);
}

void WebBrowserHost::onBrowserClosed(int browser_id) {
    // 🔴 按 browser identifier 精确匹配（不再经 tab_id 二次反查 ⇒ tab 已被删时也不会误伤别人）。
    WebTab* t = tabs_.findByBrowser(browser_id);
    if (!t) return;
    t->browser = nullptr;
    t->browser_id = 0;
    if (t->state == WebTabState::kClosing) tabs_.erase(t->id);
}

void WebBrowserHost::onLoadingState(int browser_id, bool loading, bool can_back, bool can_forward) {
    WebTab* t = tabs_.findByBrowser(browser_id);
    if (!t) return;
    t->loading = loading;
    t->can_back = can_back;
    t->can_forward = can_forward;
    emitNavEvent(*t);
}

void WebBrowserHost::onAddressChanged(int browser_id, const std::string& url) {
    WebTab* t = tabs_.findByBrowser(browser_id);
    if (!t) return;
    t->url = url;
    emitNavEvent(*t);
}

void WebBrowserHost::onTitleChanged(int browser_id, const std::string& title) {
    WebTab* t = tabs_.findByBrowser(browser_id);
    if (!t) return;
    t->title = title;
    emitNavEvent(*t);
}

// ---- 网页里的「另开链接」：留在程序内，在内置浏览器里新开 tab ----

bool WebBrowserHost::onNewTabRequest(const std::string& url, const std::string& base_url) {
    // 没有落位矩形 ⇒ 不建 tab（原生窗口没地方放，会变成孤儿窗口浮在应用上）。
    if (!has_rect_) return true;
    const std::string u = resolveAgainstBase(url, base_url);
    if (u.empty()) return true;
    // 🔴 用户 2026-11-01 口径：**第 1 个外链新开 tab，第 2 个起在当前页面打开**。
    //    为什么：网页里点一个链接就多一颗 tab ⇒ 点几下就撑满（页签条挤成一条细横条）。
    //    判据 = 当前还开着的「外链 tab」有没有：没有 ⇒ 第一个外链照旧新开；有 ⇒ 在当前 tab 加载。
    if (tabs_.hasLinkTab()) {
        WebTab* cur = activeTab();
        if (cur) {
            std::string err;
            load(cur->id, u, &err);
            return true;
        }
    }
    std::string err;
    const int id = createTab(0, u, true, &err);
    if (!id) return true;
    pushTabsEvent();
    return true;
}

// ---- 事件出口 / 状态 ----

void WebBrowserHost::pushEvent(const std::string& json) {
    CefRefPtr<CefFrame> f = MainBrowserFrame();
    if (!f) return;
    const std::string js = "window.__memocWebEvent && window.__memocWebEvent(" + json + ")";
    f->ExecuteJavaScript(js, f->GetURL(), 0);
}

void WebBrowserHost::emitNavEvent(const WebTab& t) {
    pushEvent("{\"t\":\"web_nav\",\"tabId\":" + std::to_string(t.id) +
              ",\"url\":\"" + jsonEscape(t.url) + "\",\"title\":\"" + jsonEscape(t.title) +
              "\",\"loading\":" + (t.loading ? "true" : "false") +
              ",\"canBack\":" + (t.can_back ? "true" : "false") +
              ",\"canForward\":" + (t.can_forward ? "true" : "false") + "}");
}

// 全部 tab 的状态片段：[{"id":..,"url":"..","title":"..","loading":..,"canBack":..,"canForward":..}]
// 🔴 正在关闭的 tab 不列出来（前端已经把它关掉了 ⇒ 别再发回去 ⇒ 前端会多出一颗「复活」的 tab）。
std::string WebBrowserHost::tabsJson() const {
    std::string out = "[";
    bool first = true;
    tabs_.forEach([&](const WebTab& t) {
        if (t.state == WebTabState::kClosing) return;
        if (!first) out += ",";
        first = false;
        out += "{\"id\":" + std::to_string(t.id) +
               ",\"url\":\"" + jsonEscape(t.url) +
               "\",\"title\":\"" + jsonEscape(t.title) +
               "\",\"loading\":" + (t.loading ? "true" : "false") +
               ",\"canBack\":" + (t.can_back ? "true" : "false") +
               ",\"canForward\":" + (t.can_forward ? "true" : "false") +
               ",\"fromLink\":" + (t.from_link ? "true" : "false") + "}";
    });
    out += "]";
    return out;
}

// 全量 tab 状态事件：前端据此同步「后端自己开的 tab」（网页里的链接弹出来的那个）。
void WebBrowserHost::pushTabsEvent() {
    pushEvent("{\"t\":\"web_tabs\",\"active\":" + std::to_string(active_) +
              ",\"tabs\":" + tabsJson() + "}");
}

std::string WebBrowserHost::stateJson() const {
    return "{\"ok\":true,\"active\":" + std::to_string(active_) + ",\"tabs\":" + tabsJson() + "}";
}

namespace {

// 命令实现（midware 接缝的窗口层一侧）。
midware::WebBrowserCmdResult runWebCmd(const std::string& cmd, const std::string& args) {
    midware::WebBrowserCmdResult r;
    WebBrowserHost& h = WebBrowserHost::instance();
    std::string err;
    if (cmd == "web_open") {
        const int id = h.open((int)argNum(args, "tabId", 0), argStr(args, "url"),
                              (int)argNum(args, "x", 0), (int)argNum(args, "y", 0),
                              (int)argNum(args, "w", 0), (int)argNum(args, "h", 0), &err);
        if (!id) { r.err = err.empty() ? "open 失败" : err; return r; }
    } else if (cmd == "web_switch") {
        if (!h.switchTab((int)argNum(args, "tabId", 0), &err)) {
            r.err = err.empty() ? "切换失败" : err; return r;
        }
    } else if (cmd == "web_close") {
        // active = 关完后该激活哪个 tab（前端算好 ⇒ 后端跟随；-1 = 后端自己挑）。
        const int next = (int)argNum(args, "active", -1);
        for (int id : argIds(args, "ids")) h.closeTab(id, next);
    } else if (cmd == "web_load") {
        if (!h.load((int)argNum(args, "tabId", 0), argStr(args, "url"), &err)) {
            r.err = err.empty() ? "load 失败" : err; return r;
        }
    } else if (cmd == "web_nav") {
        if (!h.nav((int)argNum(args, "tabId", 0), argStr(args, "action"), &err)) {
            r.err = err.empty() ? "nav 失败" : err; return r;
        }
    } else if (cmd == "web_rect") {
        h.setRect((int)argNum(args, "x", 0), (int)argNum(args, "y", 0),
                  (int)argNum(args, "w", 0), (int)argNum(args, "h", 0));
    } else if (cmd == "web_hide") {
        h.hide();
    } else if (cmd != "web_state") {
        r.err = "未知命令: " + cmd;
        return r;
    }
    r.ok = true;
    r.json = h.stateJson();
    return r;
}

} // namespace

void RegisterWebBrowserSink() {
    midware::SetWebBrowserSink(runWebCmd);
}

} // namespace webviewwin
