// infra/skill/skill_store.cpp —— 技能索引实现：扫目录 + 解析 frontmatter + 读全文
#include "infra/skill/skill_store.h"

#include "storage/product/register/paths/paths.h"

#include "../../../utils/support/json_mini.h"
#include "../../../utils/support/path_util.h"
#include "../../../utils/support/text_util.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace agent::infra::skill {

namespace fs = std::filesystem;

namespace {

/// frontmatter 只在文件开头 ⇒ 读头部就够（省 IO）。
constexpr size_t kHeadBytes = 4096;

/// 目录项路径转 UTF-8（Windows 的 path::string() 会按本地代码页丢中文）。
std::string pathToUtf8(const fs::path& p) {
#ifdef _WIN32
    return memoc::util::wideToUtf8(p.wstring());
#else
    return p.string();
#endif
}

/// 读文件前 kHeadBytes 字节；读不到返回空串。
std::string readHead(const std::string& path) {
    std::ifstream in(memoc::util::utf8Path(path), std::ios::binary);
    if (!in) return std::string();
    std::string buf(kHeadBytes, '\0');
    in.read(&buf[0], static_cast<std::streamsize>(kHeadBytes));
    return buf.substr(0, static_cast<size_t>(in.gcount()));
}

/// 去掉首尾空白与成对引号。
std::string trimValue(std::string v) {
    const auto isSpace = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!v.empty() && isSpace(v.front())) v.erase(v.begin());
    while (!v.empty() && isSpace(v.back())) v.pop_back();
    if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') ||
                          (v.front() == '\'' && v.back() == '\''))) {
        v = v.substr(1, v.size() - 2);
    }
    return v;
}

/// 解析 frontmatter 里的 name / slug / description（没有 frontmatter ⇒ 留空）。
void parseFrontmatter(const std::string& head, std::string* name, std::string* slug,
                      std::string* desc) {
    size_t pos = 0;
    while (pos < head.size() && (head[pos] == '\r' || head[pos] == '\n' || head[pos] == ' ')) ++pos;
    if (head.compare(pos, 3, "---") != 0) return;
    pos += 3;
    while (pos < head.size()) {
        size_t eol = head.find('\n', pos);
        if (eol == std::string::npos) eol = head.size();
        const std::string line = head.substr(pos, eol - pos);
        pos = eol + 1;
        const std::string t = trimValue(line);
        if (t == "---") return;
        const size_t colon = t.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trimValue(t.substr(0, colon));
        const std::string val = trimValue(t.substr(colon + 1));
        if (key == "name" && name->empty()) *name = val;
        if (key == "slug" && slug->empty()) *slug = val;
        if (key == "description" && desc->empty()) *desc = val;
    }
}

/// 小写比较（技能名大小写不敏感：frontmatter name 常是 "Git"，目录名却是 "git"）。
std::string lowerAscii(const std::string& s) {
    std::string out = s;
    for (auto& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

/// 条目是否命中查询名（技能名 / slug / 目录名，任一相等即可，大小写不敏感）。
bool matchesName(const SkillEntry& e, const std::string& query) {
    const std::string q = lowerAscii(query);
    if (q.empty()) return false;
    return lowerAscii(e.name) == q || lowerAscii(e.slug) == q || lowerAscii(e.dirName) == q;
}

/// 条目是否命中相对路径（@命名空间/名字）—— 比名字精确，**同名技能靠它区分**。
bool matchesRel(const SkillEntry& e, const std::string& query) {
    const std::string q = lowerAscii(query);
    if (q.empty()) return false;
    return lowerAscii(e.rel) == q;
}

/// 相对技能根的路径（@命名空间/名字）；不在根下则回退目录名。
/// 分隔符统一成正斜杠：与 skillhub 的「@命名空间/名字」形态一致，跨平台也一致。
std::string relPathOf(const std::string& dir, const std::string& root) {
    if (root.empty()) return std::string();
    std::string d = dir;
    std::string r = root;
    for (auto& c : d) { if (c == '/') c = '\\'; }
    for (auto& c : r) { if (c == '/') c = '\\'; }
    if (d.size() <= r.size() || d.compare(0, r.size(), r) != 0) return std::string();
    std::string rel = d.substr(r.size());
    while (!rel.empty() && (rel.front() == '\\' || rel.front() == '/')) rel.erase(rel.begin());
    for (auto& c : rel) { if (c == '\\') c = '/'; }
    return rel;
}

/// 抽 frontmatter 里 metadata 的 JSON 文本（metadata: 同行或后续几行的 {...}）。
/// 找不到 / 不是键位置 ⇒ 空串。
std::string metadataJsonOf(const std::string& head) {
    size_t pos = head.find("metadata:");
    if (pos == std::string::npos) return std::string();
    if (pos != 0) {
        const size_t ls = head.rfind('\n', pos);
        const size_t first = (ls == std::string::npos) ? 0 : ls + 1;
        if (head.find_first_not_of(" \t", first) != pos) return std::string();
    }
    const size_t open = head.find('{', pos);
    if (open == std::string::npos) return std::string();
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (size_t i = open; i < head.size(); ++i) {
        const char c = head[i];
        if (inStr) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return head.substr(open, i - open + 1);
    }
    return std::string();
}

/// 从 metadata 的 JSON 里取 emoji（namespace 名不固定：clawdbot / openclaw / …）。
std::string emojiOf(const std::string& json) {
    if (json.empty()) return std::string();
    json_mini::Value root;
    try {
        root = json_mini::parse(json);
    } catch (const std::exception&) {
        return std::string();
    }
    if (!root.isObject()) return std::string();
    for (const auto& kv : root.obj) {
        const json_mini::Value* e = kv.second.get("emoji");
        if (e && e->type == json_mini::Value::String) return e->str;
    }
    return std::string();
}

/// 把一个技能目录收进索引（读 frontmatter 的 name / slug / description / emoji）。
void addEntry(const fs::path& dir, std::vector<SkillEntry>* out) {
    SkillEntry e;
    e.dir = pathToUtf8(dir);
    e.file = e.dir + "/SKILL.md";
    e.dirName = pathToUtf8(dir.filename());
    e.rel = relPathOf(e.dir, SkillStore::skillsDir());
    if (e.rel.empty()) e.rel = e.dirName;
    const std::string head = readHead(e.file);
    parseFrontmatter(head, &e.name, &e.slug, &e.description);
    e.emoji = emojiOf(metadataJsonOf(head));
    if (e.name.empty()) e.name = e.dirName;
    if (e.slug.empty()) e.slug = e.dirName;
    out->push_back(e);
}

/// 收集一个目录下的技能：<dir>/SKILL.md，或 <dir>/<子目录>/SKILL.md。
/// skillhub 官方 CLI 装带命名空间的技能时落在 <skills>/@命名空间/名字/（两层），只扫一层会漏。
void collectDir(const fs::path& dir, std::vector<SkillEntry>* out) {
    std::error_code ec;
    if (fs::exists(dir / "SKILL.md", ec)) {
        addEntry(dir, out);
        return;
    }
    for (const auto& sub : fs::directory_iterator(dir, ec)) {
        std::error_code se;
        if (!sub.is_directory(se)) continue;
        if (!fs::exists(sub.path() / "SKILL.md", se)) continue;
        addEntry(sub.path(), out);
    }
}

/// 扫一遍技能根 ⇒ 新索引（不碰成员，调用方决定怎么发布）。
std::shared_ptr<const std::vector<SkillEntry>> buildIndex() {
    std::vector<SkillEntry> out;
    const std::string root = SkillStore::skillsDir();
    std::error_code ec;
    const fs::path rootPath = memoc::util::utf8Path(root);
    if (fs::is_directory(rootPath, ec)) {
        for (const auto& de : fs::directory_iterator(rootPath, ec)) {
            std::error_code sub;
            if (!de.is_directory(sub)) continue;
            collectDir(de.path(), &out);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const SkillEntry& a, const SkillEntry& b) { return a.name < b.name; });
    return std::make_shared<const std::vector<SkillEntry>>(std::move(out));
}

/// 技能根目录的修改时间（增删技能目录会变；0 表示读不到）。
long long rootStamp() {
    std::error_code ec;
    const fs::path rootPath = memoc::util::utf8Path(SkillStore::skillsDir());
    const fs::file_time_type ft = fs::last_write_time(rootPath, ec);
    if (ec) return 0;
    return static_cast<long long>(ft.time_since_epoch().count());
}

}  // namespace

SkillStore& SkillStore::instance() {
    static SkillStore s;
    return s;
}

std::string SkillStore::skillsDir() {
    return agent::storage::product::paths::storageRoot() + "/skills";
}

void SkillStore::refresh() {
    std::lock_guard<std::mutex> guard(mu_);
    rebuildLocked();
}

std::shared_ptr<const std::vector<SkillEntry>> SkillStore::snapshot() {
    std::lock_guard<std::mutex> guard(mu_);
    if (!snap_ || snap_stamp_ != rootStamp()) rebuildLocked();
    return snap_;
}

void SkillStore::rebuildLocked() {
    snap_ = buildIndex();
    snap_stamp_ = rootStamp();
}

std::optional<SkillEntry> SkillStore::find(const std::string& name) {
    const std::shared_ptr<const std::vector<SkillEntry>> snap = snapshot();
    if (!snap) return std::nullopt;
    for (const SkillEntry& e : *snap) {
        if (matchesRel(e, name)) return e;
    }
    for (const SkillEntry& e : *snap) {
        if (matchesName(e, name)) return e;
    }
    return std::nullopt;
}

std::string SkillStore::listBlock() {
    const std::shared_ptr<const std::vector<SkillEntry>> snap = snapshot();
    if (!snap || snap->empty()) return std::string();
    std::ostringstream s;
    s << "\n已安装技能（先用 skill 工具按名字取全文，再照技能里的步骤做）：\n";
    for (const SkillEntry& e : *snap) {
        s << "- " << e.name;
        if (!e.description.empty()) s << "：" << e.description;
        s << "\n";
    }
    return s.str();
}

std::string SkillStore::readSkill(const std::string& name) {
    const std::optional<SkillEntry> e = find(name);
    if (!e) return std::string();
    std::ifstream in(memoc::util::utf8Path(e->file), std::ios::binary);
    if (!in) return std::string();
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string SkillStore::namesText() {
    const std::shared_ptr<const std::vector<SkillEntry>> snap = snapshot();
    if (!snap) return std::string();
    std::string out;
    for (const SkillEntry& e : *snap) {
        if (!out.empty()) out += ", ";
        out += e.name;
    }
    return out;
}

}  // namespace agent::infra::skill