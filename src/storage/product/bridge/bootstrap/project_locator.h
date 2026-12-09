// product/bridge/bootstrap/project_locator.h —— cwd → pid 单点定位
// 业务场景:midware 启动不知项目对应 pid;locate(abs_cwd) 自动找 / 建。
#pragma once

#include <string>

namespace agent::storage::product::bridge {

// abs_cwd 绝对路径;display_name 可空(空 = abs_cwd basename)
// 找到或新建后返回 pid;失败返回 0 且 *err 非空。
long long Locate(const std::string& abs_cwd,
                 const std::string& display_name,
                 std::string* err);

}  // namespace agent::storage::product::bridge
