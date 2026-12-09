// runtime_manager_install.cpp —— 安装链路：走全局下载管理器 + 下载完成后落盘解压
#include "runtime_manager.h"

#include "../_util/midware_download.h"
#include "download/manager/dl_manager.h"
#include "runtime_catalog.h"
#include "runtime_events.h"
#include "runtime_extract.h"
#include "runtime_install_layout.h"
#include "runtime_store.h"
#include "support/path_util.h"
#include "utils/support/thread_guard.h"
#include "utils/support/warn_log.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace midware::runtime {

namespace {

/// 下载任务的业务标签前缀（runtime:<lang>:<version>）。
const char kTagPrefix[] = "runtime:";

/// 解析 tag ⇒ (语言, 版本)；不是运行时任务返回 false。
bool parseTag(const std::string& tag, std::string* lang, std::string* ver) {
    if (tag.rfind(kTagPrefix, 0) != 0) return false;
    const std::string rest = tag.substr(std::strlen(kTagPrefix));
    const size_t pos = rest.find(':');
    if (pos == std::string::npos) return false;
    *lang = rest.substr(0, pos);
    *ver = rest.substr(pos + 1);
    return !lang->empty() && !ver->empty();
}

/// 写目录里的 .size（安装体积；界面只给已装版本显示体积）。
void writeSizeFile(const std::string& dir, long long bytes) {
    std::ofstream out(memoc::util::utf8Path(dir + "/.size"), std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << bytes;
}

}  // namespace

void RuntimeManager::ensureListener() {
    if (listenerReady_) return;
    listenerReady_ = true;
    midware::addDownloadListener([this](long long id, const std::string& tag, const std::string& state,
                                        const std::string& filePath, const std::string& error) {
        onDownloadEvent(id, tag, state, filePath, error);
    });
}

void RuntimeManager::onDownloadEvent(long long id, const std::string& tag, const std::string& state,
                                     const std::string& filePath, const std::string& error) {
    if (state != "completed" || filePath.empty()) return;
    std::string lang;
    std::string ver;
    if (!parseTag(tag, &lang, &ver)) return;
    {
        std::lock_guard<std::mutex> g(installMu_);
        if (!installedDownloads_.insert(id).second) return;
    }
    RuntimeManager* self = this;
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    std::thread([self, lang, ver, filePath] {
        memoc::util::thread_guard::Context gctx;
        gctx.module = "runtime_install";
        gctx.detail = lang + ":" + ver;
        memoc::util::thread_guard::run(gctx,
            [self, lang, ver, filePath] { self->performInstall(lang, ver, filePath); },
            [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("运行时安装线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
    }).detach();
}

void RuntimeManager::performInstall(const std::string& lang, const std::string& version,
                                    const std::string& archivePath) {
    const LangDef* def = Catalog::instance().find(lang);
    if (!def) return;
    const std::string key = lang + ":" + version;
    InstallState running;
    running.state = "installing";
    store_->writeInstallState(key, running);

    std::string err;
    const std::string dest = store_->userDir(lang, version);
    bool ok = false;
    if (def->installKind == "zip") {
        // 临时目录必须**放在语言目录之外**（.tmp-<lang>-<ver>）：放在里面会被
        // 「已装版本列表」当成一个版本列出来（界面凭空多一行 <ver>.tmp）。
        const std::string tmp = store_->runtimesRoot() + "/.tmp-" + lang + "-" + version;
        store_->removeTree(tmp);
        ok = extractArchive(archivePath, tmp, &err);
        if (ok) ok = applyInstallLayout(def->installLayout, def->installSubpath, tmp, version, &err);
        if (ok) ok = promoteDir(tmp, dest, &err);
        if (!ok) store_->removeTree(tmp);
    } else if (def->installKind == "exe") {
        store_->ensureDir(store_->runtimesRoot() + "/" + lang);
        store_->removeTree(dest);
        ok = runSilentInstaller(archivePath, def->silentArgs, dest, &err);
    } else {
        err = "该语言不支持自动安装";
    }
    if (!ok) {
        InstallState bad;
        bad.state = "failed";
        bad.error = err;
        store_->writeInstallState(key, bad);
        // 安装失败也进事件流：界面按事件弹提示，不再自己比对前后快照。
        const std::string label = def->name + " " + version;
        InstallEvents::instance().push(lang, version, "failed",
                                       err.empty() ? (label + " 安装失败") : err);
        return;
    }
    writeSizeFile(dest, store_->dirSize(dest));
    InstallState done;
    store_->writeInstallState(key, done);
    InstallEvents::instance().push(lang, version, "installed",
                                   def->name + " " + version + " 安装完成");
}

bool RuntimeManager::promoteDir(const std::string& tmp, const std::string& dest, std::string* err) {
    store_->ensureDir(store_->runtimesRoot());
    const size_t slash = dest.find_last_of('/');
    if (slash != std::string::npos) store_->ensureDir(dest.substr(0, slash));
    store_->removeTree(dest);
    std::error_code ec;
    std::filesystem::rename(memoc::util::utf8Path(tmp), memoc::util::utf8Path(dest), ec);
    if (ec) {
        if (err) *err = "落盘失败：" + ec.message();
        return false;
    }
    return true;
}

std::string RuntimeManager::resolveVersionUrl(const LangDef& def, const std::string& version) {
    const auto cache = store_->readVersionCache();
    const auto cit = cache.find(def.id);
    if (cit != cache.end()) {
        for (const auto& s : cit->second) {
            if (s.version == version && !s.url.empty()) return s.url;
        }
    }
    for (const auto& s : def.seedVersions) {
        if (s.version == version && !s.url.empty()) return s.url;
    }
    return substTemplate(def.archiveUrl, def.versionPrefix + version, version);
}

std::string RuntimeManager::resolveVersionBuild(const LangDef& def, const std::string& version) {
    const auto cache = store_->readVersionCache();
    const auto cit = cache.find(def.id);
    if (cit != cache.end()) {
        for (const auto& s : cit->second) {
            if (s.version == version) return s.build;
        }
    }
    for (const auto& s : def.seedVersions) {
        if (s.version == version) return s.build;
    }
    return std::string();
}

std::vector<std::string> RuntimeManager::resolveVersionSources(const LangDef& def, const std::string& version,
                                                               const std::string& primaryUrl) {
    std::vector<std::string> out;
    const std::string raw = def.versionPrefix + version;
    const std::string build = resolveVersionBuild(def, version);
    for (const std::string& tpl : def.mirrorUrls) {
        const std::string u = substTemplate(tpl, raw, version, build);
        if (!u.empty()) out.push_back(u);
    }
    // 基址形态：镜像同步的是同一棵树 ⇒ 基址 + 原地址的路径部分就是镜像上的同一份文件。
    const size_t scheme = primaryUrl.find("://");
    const size_t slash = (scheme == std::string::npos) ? std::string::npos
                                                        : primaryUrl.find('/', scheme + 3);
    if (slash != std::string::npos) {
        for (const std::string& base : def.mirrorBases) {
            if (base.empty()) continue;
            out.push_back(base + primaryUrl.substr(slash));
        }
    }
    return out;
}

bool RuntimeManager::install(const std::string& lang, const std::string& version,
                             std::string* tag, long long* downloadId, std::string* err) {
    const LangDef* def = Catalog::instance().find(lang);
    if (!def) {
        if (err) *err = "未知语言：" + lang;
        return false;
    }
    if (def->installKind == "none") {
        if (err) *err = lang + " 不支持自动安装";
        return false;
    }
    if (!resolveRuntimeDir(*def, version).empty()) {
        if (err) *err = lang + " " + version + " 已安装";
        return false;
    }
    const std::string raw = def->versionPrefix + version;
    const std::string build = resolveVersionBuild(*def, version);
    agent::download::manager::DownloadRequest req;
    req.url = resolveVersionUrl(*def, version);
    req.fileName = substTemplate(def->archiveName, raw, version, build);
    req.subDir = "runtime";
    req.tag = "runtime:" + lang + ":" + version;
    if (req.url.empty()) {
        if (err) *err = "下载地址为空";
        return false;
    }
    // 候选源（公共镜像）：同一份文件的多个可达地址 ⇒ 下载内核探测后跨源分片并发。
    req.mirrorUrls = resolveVersionSources(*def, version, req.url);
    // 额外请求头（catalog 声明）：GitHub 资产端点必须带 Accept: application/octet-stream。
    req.headers = def->downloadHeaders;
    std::string derr;
    const long long id = midware::downloadManager().enqueue(req, &derr);
    if (id <= 0) {
        if (err) *err = derr.empty() ? "入队失败" : derr;
        return false;
    }
    if (tag) *tag = req.tag;
    if (downloadId) *downloadId = id;
    return true;
}

}  // namespace midware::runtime
