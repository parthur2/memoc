// midware/_util/midware_download.cpp —— 下载管理器的 midware 层唯一入口
#include "midware_download.h"

#include "download/manager/dl_manager.h"
#include "storage/product/register/paths/paths.h"

namespace midware {

agent::download::manager::DownloadManager& downloadManager() {
    auto& m = agent::download::manager::DownloadManager::instance();
    m.init(agent::storage::product::paths::storageRoot());
    return m;
}

void addDownloadListener(DownloadEvent cb) {
    downloadManager().addListener([cb](const agent::download::manager::DownloadRow& row) {
        cb(row.id, row.tag, row.state, row.filePath, row.error);
    });
}

}  // namespace midware
