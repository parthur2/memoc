// midware/web_browser_sink.cpp —— 内置浏览器接缝实现（sink 注册 + 触发入口）。
#include "web_browser_sink.h"

namespace midware {
namespace {

// 已注册的实现（窗口层启动时注册一次）。
std::function<WebBrowserCmdResult(const std::string&, const std::string&)>& sinkSlot() {
    static std::function<WebBrowserCmdResult(const std::string&, const std::string&)> f;
    return f;
}

} // namespace

void SetWebBrowserSink(std::function<WebBrowserCmdResult(const std::string&,
                                                           const std::string&)> f) {
    sinkSlot() = std::move(f);
}

WebBrowserCmdResult NotifyWebBrowser(const std::string& cmd, const std::string& args_json) {
    WebBrowserCmdResult r;
    auto& f = sinkSlot();
    if (!f) {
        r.err = "not_implemented";
        return r;
    }
    r = f(cmd, args_json);
    return r;
}

} // namespace midware
