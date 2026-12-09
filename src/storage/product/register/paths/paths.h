// product/paths/paths.h —— 全仓唯一路径口径 + 路径迁移 + 文件系统工具
// 启动后 Storage::open 第一行调 migrateRootRename() 做 M1 root 搬家。
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace agent::storage::product::paths {

std::filesystem::path fsPath(const std::string& s);

std::string exeDir();
std::string storageRoot();
std::string logsRoot();

std::string registryDb(const std::string& root);
std::string projectDir(const std::string& root, long long wsId, long long id);
std::string projectDb(const std::string& root, long long wsId, long long id);
std::string inboxDb(const std::string& root, long long wsId);
std::string trashDir(const std::string& root);

void migrateRootRename();
void migrateWsLayout(const std::string& root,
                     const std::function<long long(long long)>& resolveWs);

std::string logDirForProject(std::string_view logs_root,
                             std::string_view project_path,
                             std::string_view conversation_id);

std::string normalizePath(std::string_view abs);
std::string normalizePathKey(std::string_view abs);
std::string sanitizeDirName(std::string_view name);

bool ensureDir(const std::string& dir, std::string* err = nullptr);
bool pathExists(const std::string& p);
bool isDirectory(const std::string& p);
bool moveToTrash(const std::string& dir, const std::string& trash,
                 std::string* err = nullptr);

}  // namespace agent::storage::product::paths