// utils/support/file_trash.h —— 项目内回收站（软删除）：移动 + 重名加序号 + 索引 + 到期清理 + 还原。
// 垃圾桶 = <项目目录>/memoc/tmp/remove/（与 grep 缓存同一套「项目内临时目录」约定）。
// 删掉的文件不是真删，而是**移进垃圾桶**，保留 30 天；每次删除顺带清掉过期条目。
#pragma once

#include <string>
#include <vector>

namespace memoc::util {

/// 垃圾桶根目录（相对项目目录）。
inline constexpr const char* kTrashDirRel = "memoc/tmp/remove";

/// 垃圾桶里保留多少天（到期自动清掉）。
inline constexpr int kTrashKeepDays = 30;

/// 一次软删除的结果。
struct TrashMoveResult {
    bool ok = false;         // 是否成功
    std::string origin;      // 原相对路径（相对项目目录）
    std::string stored;      // 垃圾桶内路径（相对项目目录）
    std::string renamed;     // 被加序号让位的旧文件路径（相对项目目录；无则空）
    std::string err;         // 失败原因
};

/// 垃圾桶根目录的绝对路径；project_dir 为空 ⇒ 空串。
std::string trashRoot(const std::string& project_dir);

/// 软删除：把 abs_src 移进垃圾桶（保留原相对路径 rel_origin）。
/// 目标已存在 ⇒ 旧文件加序号让位（a.txt → a.1.txt），并把让位路径写进 result.renamed。
/// 参数：project_dir = 项目目录；abs_src = 源文件绝对路径；rel_origin = 源相对路径；result = 出参。
TrashMoveResult trashMove(const std::string& project_dir, const std::string& abs_src,
                           const std::string& rel_origin);

/// 还原：把垃圾桶里的 stored_rel 移回它原来的相对路径（按索引查 origin）。
/// 参数：project_dir = 项目目录；stored_rel = 垃圾桶内路径（相对项目目录）；out_origin = 出参；err = 错误原因。
bool trashRestore(const std::string& project_dir, const std::string& stored_rel,
                  std::string* out_origin, std::string* err);

/// 清理超过保留期的条目（默认 30 天）；返回清掉的条目数。
int trashPurgeExpired(const std::string& project_dir);

/// 读索引（index.jsonl，每行一条 JSON）；返回原始行。
std::vector<std::string> trashIndexLines(const std::string& project_dir);

}  // namespace memoc::util
