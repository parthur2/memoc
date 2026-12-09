// runtime_test_shared.h —— runtime_test 与 runtime_env_test 共享的断言计数
#pragma once

namespace memoc_test {

/// 通过的断言数。
extern int g_pass;

/// 失败的断言数。
extern int g_fail;

}  // namespace memoc_test
