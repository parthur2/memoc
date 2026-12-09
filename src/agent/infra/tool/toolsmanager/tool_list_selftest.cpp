// tool_list_selftest.cpp —— 打印进程级 builtin 工具清单（名字 + 有无执行器），供闸门核对。
#include "infra/tool/toolsmanager/tool_registry.h"

#include <cstdio>
#include <string>

int main() {
    for (const agent::infra::tool_registry::Entry& e : agent::infra::tool_registry::all()) {
        std::printf("%s\t%d\n", e.def.name.c_str(), e.exec ? 1 : 0);
    }
    return 0;
}
