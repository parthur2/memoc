// product/bridge/bootstrap/registry_bootstrap.h —— 一次性注册表 / 项目 / 配置装配
// midware 启动期调一次 Bootstrap(opt, ctx, err),把 AgentContext 填好。
// 之后业务方(infra/agent)只读 ctx,不直读 ConfigStore,实现"行为差异 = 配置数据"。
#pragma once

#include <string>

#include "infra/entity/context.h"

#include "storage/product/bridge/bootstrap/bootstrap_options.h"

namespace agent::storage::product::bridge {

bool Bootstrap(const BootstrapOptions& opt,
               agent::infra::AgentContext* ctx,
               std::string* err);

}  // namespace agent::storage::product::bridge
