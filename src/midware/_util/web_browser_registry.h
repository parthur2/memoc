// web_browser_registry.h —— 内置浏览器的 browser id 登记（render 侧据此**不注入** window.cppBridge）。
#pragma once

namespace midware {

// 登记内置浏览器的 browser id（窗口层在 browser 创建后登记）。
void RegisterWebBrowserId(int id);

// 注销内置浏览器的 browser id（browser 关闭时）。
void UnregisterWebBrowserId(int id);

// 该 browser id 是不是内置浏览器 —— render 侧据此**不注入** cppBridge。
bool IsWebBrowserId(int id);

} // namespace midware
