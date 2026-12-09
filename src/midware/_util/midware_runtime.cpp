// midware/_util/midware_runtime.cpp —— 运行时管理器的 midware 层唯一入口
#include "midware_runtime.h"

#include "../runtime/runtime_manager.h"
#include "storage/product/register/paths/paths.h"

namespace midware {

midware::runtime::RuntimeManager& runtimeManager() {
    auto& m = midware::runtime::RuntimeManager::instance();
    m.init(agent::storage::product::paths::storageRoot(), agent::storage::product::paths::exeDir());
    return m;
}

void setupRuntimeEnv() {
    auto& m = runtimeManager();
    // 启动期就写 skillhub 命令 shim：applyEnv 只在起子进程时才被回调，
    // 等它触发会漏掉「刚启动还没起子进程」的那段窗口（此时界面里已经能装 skillhub）。
    m.writeSkillhubShim();
}

}  // namespace midware
