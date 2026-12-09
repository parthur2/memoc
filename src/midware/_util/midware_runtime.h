// midware/_util/midware_runtime.h —— midware 层的运行时管理器入口（语言与版本）
#pragma once

namespace midware::runtime {
class RuntimeManager;
}

namespace midware {

/// 运行时管理器（懒初始化：存储根 = paths::storageRoot()，程序目录 = paths::exeDir()）。
/// 其它模块用运行时的用法：
///   midware::runtimeManager().list(midware::runtime::Scope::Global, "", &err);
midware::runtime::RuntimeManager& runtimeManager();

/// 启动期装配：初始化运行时管理器并注册子进程环境注入（PATH + skillhub 变量）。
/// 幂等；app 启动时调一次即可（之后所有子进程都带正确的 PATH）。
void setupRuntimeEnv();

}  // namespace midware
