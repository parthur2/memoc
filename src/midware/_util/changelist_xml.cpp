// changelist_xml.cpp —— changelist XML 聚合实现（转发到 utils 层公共组件）
// 形态：<changelist><filechange action=file_edit ok=true lastupdate="…" size=1.2kb addlines=10
//         remoelines=2 ms=15>./src/foo.cpp</filechange></changelist>；按文件唯一(增删行数累加)。
#include "changelist_xml.h"

namespace midware {

std::string buildChangelistXml(const std::vector<FileChangeItem>& items) {
    return memoc::util::buildChangelistXml(items);
}

bool isFileMutatingAction(const std::string& action) {
    return memoc::util::isFileMutatingAction(action);
}

}  // namespace midware
