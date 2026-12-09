// builtin_tools_test —— 全部内置工具的「定义契约 + 可达性 + 行为」总闸门。
#include "tool_test_util.h"

namespace builtin_tools_test {

void runContractSuite();
void runBehaviorSuite();
void runFileDirSuite();
void runAgentCancelSuite();
void runFileOpsSuite();

}  // namespace builtin_tools_test

int main() {
    builtin_tools_test::runContractSuite();
    builtin_tools_test::runBehaviorSuite();
    builtin_tools_test::runFileDirSuite();
    builtin_tools_test::runAgentCancelSuite();
    builtin_tools_test::runFileOpsSuite();
    const int fail = builtin_tools_test::failCount();
    std::printf("\n%s\n", fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return fail == 0 ? 0 : 1;
}
