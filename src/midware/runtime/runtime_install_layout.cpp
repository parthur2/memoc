// runtime_install_layout.cpp —— 安装落地口径：flat / merge / promote
#include "runtime_install_layout.h"

#include "runtime_types.h"
#include "support/path_util.h"

#include <filesystem>
#include <vector>

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;

/// 把 src 里的内容递归搬进 dst（同名目录合并、同名文件覆盖）。
void mergeTree(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    std::vector<fs::path> entries;
    for (const auto& e : fs::directory_iterator(src, ec)) {
        if (ec) return;
        entries.push_back(e.path());
    }
    for (const auto& from : entries) {
        const fs::path to = dst / from.filename();
        std::error_code ec2;
        bool isDir = fs::is_directory(from, ec2);
        if (isDir && fs::is_directory(to, ec2)) {
            mergeTree(from, to);
            continue;
        }
        fs::remove_all(to, ec2);
        fs::rename(from, to, ec2);
    }
}

/// 删掉从 dir 往上到 root 之间的空目录（promote 后清掉版本目录）。
void pruneEmptyParents(const fs::path& dir, const fs::path& root) {
    fs::path cur = dir.parent_path();
    while (cur.string().size() > root.string().size() && cur.string() != root.string()) {
        std::error_code ec;
        if (!fs::is_empty(cur, ec)) return;
        fs::remove(cur, ec);
        cur = cur.parent_path();
    }
}

/// tmpDir 下的所有顶层目录（只取目录）。
std::vector<fs::path> topDirs(const fs::path& root) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(root, ec)) {
        if (ec) break;
        std::error_code ec2;
        if (fs::is_directory(e.path(), ec2)) out.push_back(e.path());
    }
    return out;
}

/// 在 tmpDir 里找要提升的子目录：先按 subpath 找，再按末级目录名找，最后单目录兜底。
bool findPromoteSrc(const fs::path& root, const std::string& subpath, fs::path* out) {
    std::error_code ec;
    if (!subpath.empty()) {
        const fs::path direct = root / fs::path(subpath);
        if (fs::is_directory(direct, ec)) {
            *out = direct;
            return true;
        }
        const size_t slash = subpath.find_last_of("/\\");
        const std::string leaf = slash == std::string::npos ? subpath : subpath.substr(slash + 1);
        if (!leaf.empty()) {
            for (const auto& d : topDirs(root)) {
                if (d.filename().string() == leaf) {
                    *out = d;
                    return true;
                }
            }
        }
    }
    const std::vector<fs::path> tops = topDirs(root);
    if (tops.size() == 1) {
        *out = tops.front();
        return true;
    }
    return false;
}

}  // namespace

bool applyInstallLayout(const std::string& layout, const std::string& subpath,
                        const std::string& tmpDir, const std::string& version, std::string* err) {
    if (layout.empty() || layout == "flat") return true;
    const fs::path root = memoc::util::utf8Path(tmpDir);
    if (layout == "merge") {
        for (const auto& d : topDirs(root)) {
            mergeTree(d, root);
            std::error_code ec;
            fs::remove_all(d, ec);
        }
        return true;
    }
    if (layout == "promote") {
        const std::string tpl = substTemplate(subpath, version, version);
        fs::path src;
        if (!findPromoteSrc(root, tpl, &src)) {
            if (err) *err = "包里找不到要提升的子目录：" + tpl;
            return false;
        }
        mergeTree(src, root);
        std::error_code ec;
        fs::remove_all(src, ec);
        pruneEmptyParents(src, root);
        return true;
    }
    if (err) *err = "未知的安装落地口径：" + layout;
    return false;
}

}  // namespace midware::runtime
