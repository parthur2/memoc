// runtime_events.h —— 安装事件流：安装完成 / 失败由后端判定，界面按事件弹提示。
#pragma once

#include <mutex>
#include <string>
#include <vector>

namespace midware::runtime {

/// 一条安装事件（界面按它弹提示，不再自己比对快照）。
struct InstallEvent {
    long long id = 0;      ///< 自增 id（界面拿它当增量游标）
    std::string lang;      ///< 语言 id
    std::string version;   ///< 版本号
    std::string type;      ///< installed（装好了）/ failed（装失败）
    std::string message;   ///< 给界面直接显示的文案
};

/// 安装事件队列（进程级单例；最多留 200 条，超了淘汰最老的）。
class InstallEvents {
public:
    static InstallEvents& instance();

    /// 记一条事件；返回它的 id（>0）。
    /// 参数：lang / version = 语言与版本；type = installed / failed；message = 界面直接显示的文案。
    long long push(const std::string& lang, const std::string& version,
                   const std::string& type, const std::string& message);

    /// 取 id > afterId 的事件（按 id 升序）；afterId <= 0 ⇒ 取全部。
    std::vector<InstallEvent> since(long long afterId);

private:
    std::mutex mu_;
    std::vector<InstallEvent> events_;
    long long seq_ = 0;
};

}  // namespace midware::runtime
