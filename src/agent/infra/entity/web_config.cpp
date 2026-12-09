// infra/entity/web_config.cpp —— 网络工具配置的纯逻辑
#include "infra/entity/web_config.h"

namespace agent::infra {

const WebEngineConfig* WebConfig::findEngine(const std::string& id) const {
    for (const auto& e : engines) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

}  // namespace agent::infra
