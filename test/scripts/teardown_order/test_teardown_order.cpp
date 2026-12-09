// test_teardown_order.cpp —— 静态析构顺序回归(退出期二次释放)
// 背景:Infra(后构造)先于 Agent(先构造)析构 ⇒ Agent 析构再调 Infra::shutdown() ⇒ 二次 delete ⇒ 0xC0000374。
// 用法:只构造 Agent 不显式 shutdown 直接退出；断言:进程能以 0 退出即通过。
#include <cstdio>
#include <string>

#include "infra/infra.h"
#include "product/agent.h"

int main() {
    std::string err;
    if (!agent::product::Agent::instance().init(&err)) {
        std::printf("FAIL Agent::init: %s\n", err.c_str());
        return 1;
    }
    if (!agent::infra::Infra::instance().ok()) {
        std::printf("FAIL Infra 未就绪\n");
        return 1;
    }
    std::printf("PASS teardown_order: 构造完成,交给静态析构收尾\n");
    std::fflush(stdout);
    return 0;
}
