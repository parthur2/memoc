// utils/support/file_trash.cpp —— 项目内回收站（软删除）的实现。
#include "support/file_trash.h"

#include "support/json_mini.h"
#include "support/path_util.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace memoc::util {

namespace {

namespace fs = std::filesystem;

/// 索引文件名（放在垃圾桶根下）。
constexpr const char* kIndexName = "index.jsonl";

/// 当前 Unix 秒。
long long nowSec() {
    return (long long)std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

/// 路径里是否含 ".." 段（含则拒绝，防越权写出垃圾桶）。
bool hasDotDot(const std::string& rel) {
    size_t pos = 0;
    while ((pos = rel.find("..", pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || rel[pos - 1] == '/' || rel[pos - 1] == '\\';
        const size_t end = pos + 2;
        const bool right_ok = (end >= rel.size()) || rel[end] == '/' || rel[end] == '\\';
        if (left_ok && right_ok) return true;
        pos = end;
    }
    return false;
}

/// 文件名与扩展名拆开（a.txt → a / .txt；无扩展名 → a / 空）。
void splitName(const std::string& file, std::string* stem, std::string* ext) {
    const size_t dot = file.rfind('.');
    if (dot == std::string::npos || dot == 0) {
        *stem = file;
        ext->clear();
        return;
    }
    *stem = file.substr(0, dot);
    *ext = file.substr(dot);
}

/// 垃圾桶根的绝对路径。
std::string rootOf(const std::string& project_dir) {
    if (project_dir.empty()) return std::string();
    return resolvePath(kTrashDirRel, project_dir);
}

/// 索引文件的绝对路径。
std::string indexPathOf(const std::string& project_dir) {
    const std::string root = rootOf(project_dir);
    if (root.empty()) return std::string();
    return (fs::path(root) / kIndexName).string();
}

/// 往索引追加一行。
void appendIndex(const std::string& project_dir, const std::string& line) {
    const std::string p = indexPathOf(project_dir);
    if (p.empty()) return;
    ensureParentDir(p);
    appendFile(p, line + "\n");
}

/// 重写索引（整份覆盖）。
void writeIndex(const std::string& project_dir, const std::vector<std::string>& lines) {
    const std::string p = indexPathOf(project_dir);
    if (p.empty()) return;
    ensureParentDir(p);
    std::ofstream f(utf8Path(p), std::ios::binary | std::ios::trunc);
    if (!f) return;
    for (const std::string& l : lines) f << l << "\n";
}

/// 同名时让位：旧文件加序号（a.txt → a.1.txt），新文件占原名。
/// 参数：root = 垃圾桶根；rel_origin = 原相对路径；renamed_rel = 出参（让位后的相对路径）；err = 错误原因。
bool makeRoomFor(const std::string& root, const std::string& rel_origin, std::string* renamed_rel,
                 std::string* err) {
    std::error_code ec;
    const fs::path dst = fs::path(root) / rel_origin;
    if (!fs::exists(utf8Path(dst.string()), ec)) return true;
    const std::string dir = rel_origin.find('/') == std::string::npos
                                ? std::string()
                                : rel_origin.substr(0, rel_origin.rfind('/'));
    std::string stem, ext;
    splitName(baseName(rel_origin), &stem, &ext);
    for (int n = 1; n <= 9999; ++n) {
        const std::string cand_rel =
            (dir.empty() ? std::string() : dir + "/") + stem + "." + std::to_string(n) + ext;
        const fs::path cand_abs = fs::path(root) / cand_rel;
        if (fs::exists(utf8Path(cand_abs.string()), ec)) continue;
        fs::rename(utf8Path(dst.string()), utf8Path(cand_abs.string()), ec);
        if (ec) {
            *err = "让位改名失败: " + ec.message();
            return false;
        }
        *renamed_rel = std::string(kTrashDirRel) + "/" + cand_rel;
        return true;
    }
    *err = "同名文件太多，无法加序号让位";
    return false;
}

/// 往索引追加一条删除记录（ts/origin/stored/bytes/kind）。
void appendTrashRecord(const std::string& project_dir, const std::string& rel_origin,
                       const std::string& stored, long long bytes, bool is_dir) {
    json_mini::Value rec = json_mini::Value::makeObject();
    rec.obj["ts"] = json_mini::Value::makeNumber((double)nowSec());
    rec.obj["origin"] = json_mini::Value::makeString(rel_origin);
    rec.obj["stored"] = json_mini::Value::makeString(stored);
    rec.obj["bytes"] = json_mini::Value::makeNumber((double)bytes);
    rec.obj["kind"] = json_mini::Value::makeString(is_dir ? "dir" : "file");
    appendIndex(project_dir, json_mini::dump(rec));
}

/// 条目字节数（目录记 0）。
long long sizeOfEntry(const std::string& abs_path) {
    std::error_code ec;
    if (fs::is_directory(utf8Path(abs_path), ec)) return 0;
    std::error_code sec;
    const auto sz = fs::file_size(utf8Path(abs_path), sec);
    return sec ? 0 : (long long)sz;
}

/// 在索引里找 stored_rel 对应的 origin，并产出剔除该条之后的索引行。
bool pickIndexEntry(const std::string& project_dir, const std::string& stored_rel,
                    std::string* origin, std::vector<std::string>* kept) {
    for (const std::string& line : trashIndexLines(project_dir)) {
        json_mini::Value v;
        try {
            v = json_mini::parse(line);
        } catch (const std::exception&) {
            kept->push_back(line);
            continue;
        }
        const json_mini::Value* st = v.get("stored");
        const json_mini::Value* og = v.get("origin");
        if (st && og && st->asString() == stored_rel) {
            *origin = og->asString();
            return true;
        }
        kept->push_back(line);
    }
    return false;
}

/// 删掉一个文件/目录，并顺手清掉它下面变空的父目录（直到垃圾桶根）。
void removeAndPrune(const std::string& project_dir, const std::string& abs_path) {
    std::error_code ec;
    fs::remove_all(utf8Path(abs_path), ec);
    const std::string root = rootOf(project_dir);
    if (root.empty()) return;
    fs::path cur = fs::path(abs_path).parent_path();
    const fs::path stop = fs::path(root);
    while (cur.string() != stop.string() && cur.string().size() > stop.string().size()) {
        std::error_code ec2;
        if (!fs::is_empty(cur, ec2) || ec2) break;
        fs::remove(cur, ec2);
        if (ec2) break;
        cur = cur.parent_path();
    }
}

}  // namespace

std::string trashRoot(const std::string& project_dir) {
    return rootOf(project_dir);
}

std::vector<std::string> trashIndexLines(const std::string& project_dir) {
    std::vector<std::string> out;
    const std::string p = indexPathOf(project_dir);
    if (p.empty()) return out;
    std::ifstream f(utf8Path(p), std::ios::binary);
    if (!f) return out;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

TrashMoveResult trashMove(const std::string& project_dir, const std::string& abs_src,
                           const std::string& rel_origin) {
    TrashMoveResult res;
    res.origin = rel_origin;
    if (project_dir.empty() || abs_src.empty() || rel_origin.empty()) {
        res.err = "回收站需要项目目录与源路径";
        return res;
    }
    if (hasDotDot(rel_origin)) {
        res.err = "路径含 .. ，拒绝移入回收站: " + rel_origin;
        return res;
    }
    const std::string root = rootOf(project_dir);
    if (root.empty()) {
        res.err = "回收站路径解析失败";
        return res;
    }
    const fs::path dst = fs::path(root) / rel_origin;
    // 索引与回执里都用**项目相对路径**（模型拿到就能直接喂回来做 restore）。
    res.stored = std::string(kTrashDirRel) + "/" + rel_origin;
    if (!ensureParentDir(dst.string())) {
        res.err = "建回收站目录失败: " + dst.parent_path().string();
        return res;
    }
    if (!makeRoomFor(root, rel_origin, &res.renamed, &res.err)) return res;
    std::error_code ec;
    fs::rename(utf8Path(abs_src), utf8Path(dst.string()), ec);
    if (ec) {
        res.err = "移入回收站失败: " + ec.message();
        return res;
    }
    const bool is_dir = fs::is_directory(utf8Path(dst.string()), ec);
    appendTrashRecord(project_dir, rel_origin, res.stored, sizeOfEntry(dst.string()), is_dir);
    res.ok = true;
    return res;
}

bool trashRestore(const std::string& project_dir, const std::string& stored_rel,
                  std::string* out_origin, std::string* err) {
    if (project_dir.empty()) {
        if (err) *err = "回收站需要项目目录";
        return false;
    }
    std::string origin;
    std::vector<std::string> kept;
    if (!pickIndexEntry(project_dir, stored_rel, &origin, &kept)) {
        if (err) *err = "回收站索引里没有这个条目: " + stored_rel;
        return false;
    }
    const std::string dst = resolvePath(origin, project_dir);
    if (!ensureParentDir(dst)) {
        if (err) *err = "建目标目录失败: " + dst;
        return false;
    }
    std::error_code ec;
    if (fs::exists(utf8Path(dst), ec)) {
        if (err) *err = "目标已存在，还原中止: " + origin;
        return false;
    }
    // 索引里存的是**项目相对路径** ⇒ 这里还原成绝对路径再搬。
    const std::string stored_abs = resolvePath(stored_rel, project_dir);
    fs::rename(utf8Path(stored_abs), utf8Path(dst), ec);
    if (ec) {
        if (err) *err = "还原失败: " + ec.message();
        return false;
    }
    writeIndex(project_dir, kept);
    if (out_origin) *out_origin = origin;
    return true;
}

int trashPurgeExpired(const std::string& project_dir) {
    if (project_dir.empty()) return 0;
    const long long limit = nowSec() - (long long)kTrashKeepDays * 24 * 3600;
    std::vector<std::string> lines = trashIndexLines(project_dir);
    std::vector<std::string> kept;
    int purged = 0;
    for (const std::string& line : lines) {
        json_mini::Value v;
        bool parsed = true;
        try {
            v = json_mini::parse(line);
        } catch (const std::exception&) {
            parsed = false;
        }
        const json_mini::Value* ts = parsed ? v.get("ts") : nullptr;
        const json_mini::Value* st = parsed ? v.get("stored") : nullptr;
        if (ts && st && (long long)ts->asNumber() < limit) {
            removeAndPrune(project_dir, resolvePath(st->asString(), project_dir));
            ++purged;
            continue;
        }
        kept.push_back(line);
    }
    if (purged > 0) writeIndex(project_dir, kept);
    return purged;
}

}  // namespace memoc::util
