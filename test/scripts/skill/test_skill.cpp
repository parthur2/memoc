// test_skill.cpp —— Skill 宿主回归（索引 / frontmatter / skill 工具 / {skills_block} 渲染）。
// 覆盖:建索引 / frontmatter 解析 / 无 frontmatter 回落目录名 / 读全文 / 未知技能报错 /
//       缺参数报错 / prompt 占位符渲染 / 没装技能时整段隐藏。断言:每项独立 PASS/FAIL。
#include "infra/prompt/prompt.h"
#include "infra/skill/skill_search.h"
#include "infra/skill/skill_slug.h"
#include "infra/skill/skill_store.h"
#include "infra/tool/builtin/skill/skill.h"
#include "support/text_util.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s%s%s\n", name.c_str(), detail.empty() ? "" : " | ", detail.c_str());
    }
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

/// 写一个文本文件（自动建父目录）。
void writeFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

const char* kWeatherMd =
    "---\n"
    "name: weather\n"
    "description: 查询天气并给出穿衣建议\n"
    "---\n"
    "# 天气技能\n"
    "先调用天气 API，再根据温度给建议。\n";

const char* kNotesMd =
    "# 笔记技能\n"
    "把要点写进 notes.md。\n";

// skillhub 官方 CLI 的落盘形态：带命名空间的技能放在 <skills>/@命名空间/名字/（两层）。
const char* kGitMd =
    "---\n"
    "name: Git\n"
    "slug: git\n"
    "version: 1.0.8\n"
    "description: Git 提交、分支与历史恢复\n"
    "---\n"
    "# Git 技能\n"
    "先 git status，再决定动作。\n";

// slug 与目录名不一致的情形（匹配要认 slug）。
const char* kToolsMd =
    "---\n"
    "name: Tools\n"
    "slug: toolset\n"
    "description: 一组工具说明\n"
    "---\n"
    "# 工具技能\n"
    "按正文里的步骤做事。\n";

// 同名技能：两个都叫 Dup（不同源）⇒ 相对路径必须能把它们区分开。
const char* kDupMd =
    "---\n"
    "name: Dup\n"
    "slug: dup\n"
    "description: 同名技能\n"
    "---\n"
    "# 重复技能\n"
    "正文。\n";

// 带 emoji 图标与分类的技能（官方 CLI 装出来的 frontmatter 形态）。
const char* kIconMd =
    "---\n"
    "name: Pack\n"
    "slug: pack\n"
    "description: 打包与归档\n"
    "metadata: {\"clawdbot\":{\"emoji\":\"\xF0\x9F\x93\xA6\",\"os\":[\"win32\"]}}\n"
    "---\n"
    "# 打包技能\n"
    "先确认目标目录。\n";

// 同一份 metadata 写成多行 JSON（官方 CLI 也有这种形态）。
const char* kIconMdMultiline =
    "---\n"
    "name: Doc\n"
    "slug: doc\n"
    "description: 文档处理\n"
    "metadata:\n"
    "  {\n"
    "    \"openclaw\": {\n"
    "      \"emoji\": \"\xF0\x9F\x93\x84\"\n"
    "    }\n"
    "  }\n"
    "---\n"
    "# 文档技能\n"
    "正文。\n";

/// 铺一套技能目录：两个平铺技能 + 一个命名空间（两层）技能 + 一个 slug 与目录名不同的技能 + 一对同名技能。
void setupSkills(const std::string& storage) {
    writeFile(storage + "/skills/weather/SKILL.md", kWeatherMd);
    writeFile(storage + "/skills/notes/SKILL.md", kNotesMd);
    writeFile(storage + "/skills/@ns/git/SKILL.md", kGitMd);
    writeFile(storage + "/skills/tools/SKILL.md", kToolsMd);
    writeFile(storage + "/skills/dup/SKILL.md", kDupMd);
    writeFile(storage + "/skills/@ns/dup/SKILL.md", kDupMd);
    writeFile(storage + "/skills/pack/SKILL.md", kIconMd);
    writeFile(storage + "/skills/doc/SKILL.md", kIconMdMultiline);
    writeFile(storage + "/skills/README.txt", "不是技能目录");
}

// --- 1. 索引 ---
void testIndex(const std::string& storage) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    store.refresh();
    const std::shared_ptr<const std::vector<agent::infra::skill::SkillEntry>> snap = store.snapshot();
    const std::vector<agent::infra::skill::SkillEntry>& all = *snap;
    check(all.size() == 8, "索引里有 8 个技能（含命名空间两层目录与同名技能）", std::to_string(all.size()));
    if (all.size() != 8) return;
    check(all[0].name == "Doc" && all[1].name == "Dup" && all[2].name == "Dup" &&
              all[3].name == "Git" && all[4].name == "Pack" && all[5].name == "Tools" &&
              all[6].name == "notes" && all[7].name == "weather",
          "技能按名字排序");
    check(all[7].description == "查询天气并给出穿衣建议", "frontmatter 的 description 解析正确",
          all[7].description);
    check(all[6].description.empty(), "没有 frontmatter 时 description 留空");
    check(contains(all[3].dir, "@ns") && contains(all[3].dirName, "git"),
          "命名空间两层目录被扫到", all[3].dir);
    check(all[3].rel == "@ns/git", "相对路径带命名空间（同名技能靠它区分）", all[3].rel);
    check(all[6].rel == "notes", "平铺技能的相对路径就是目录名", all[6].rel);
    check(contains(all[5].file, "SKILL.md"), "技能文件路径正确", all[5].file);
    check(all[4].emoji == "\xF0\x9F\x93\xA6", "同行 metadata 的 emoji 解析出来", all[4].emoji);
    check(all[0].emoji == "\xF0\x9F\x93\x84", "多行 metadata 的 emoji 解析出来", all[0].emoji);
    check(all[3].emoji.empty(), "没有 metadata 时 icon 留空");
    check(store.namesText().find("weather") != std::string::npos, "namesText 列出技能名");
}

// --- 1b. 名字 / slug / 目录名三种匹配 + 大小写不敏感 ---
void testNameMatching() {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    check(!store.readSkill("git").empty(), "按 slug 能读到技能");
    check(!store.readSkill("toolset").empty(), "按 slug（与目录名不同）能读到技能");
    check(!store.readSkill("WEATHER").empty(), "技能名匹配大小写不敏感");
    check(!store.readSkill("notes").empty(), "无 frontmatter 时按目录名能读到");
    check(store.find("Git").has_value(), "find 按 frontmatter name 命中");
    check(!store.find("no-such").has_value(), "find 不存在的技能返回空");
    check(!store.readSkill("@ns/git").empty(), "按相对路径能读到技能");
    check(store.find("@ns/git").has_value(), "find 按相对路径命中");
    // 🔴 同名技能：相对路径必须精确命中那一个（否则卸载会删错对象）。
    const auto byRel = store.find("@ns/dup");
    const auto byName = store.find("dup");
    check(byRel.has_value() && byRel->rel == "@ns/dup", "同名技能按相对路径精确命中",
          byRel ? byRel->rel : "(null)");
    check(byName.has_value(), "同名技能按名字也能命中其中一个");
    check(byRel.has_value() && byName.has_value() && byRel->dir != byName->dir,
          "同名技能的两种匹配指向不同条目");
}

// --- 1c. slug 解析（@命名空间/名字） ---
void testSlugParse() {
    const auto plain = agent::infra::skill::parseSlug("pdf-extract");
    check(plain.name == "pdf-extract" && plain.ns.empty(), "不带命名空间只出名字");
    const auto at = agent::infra::skill::parseSlug("@clawhub_xejrax/pdf-extract");
    check(at.name == "pdf-extract" && at.ns == "clawhub_xejrax", "@命名空间/名字 能拆开");
    const auto noAt = agent::infra::skill::parseSlug("clawhub_xejrax/pdf-extract");
    check(noAt.name == "pdf-extract" && noAt.ns == "clawhub_xejrax", "命名空间/名字 也能拆开");
}

// --- 2. prompt 清单 ---
void testListBlock() {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    const std::string block = store.listBlock();
    check(contains(block, "weather"), "清单含技能名", block);
    check(contains(block, "查询天气并给出穿衣建议"), "清单含技能说明", block);
}

// --- 3. skill 工具 ---
void testSkillTool() {
    agent::infra::AgentContext ctx;
    agent::infra::ToolCall tc;
    tc.name = "skill";
    tc.arguments_json = "{\"name\":\"weather\"}";
    const agent::infra::ToolResult r = agent::infra::builtin::skill::run(ctx, tc);
    check(r.ok, "skill 读已装技能成功", r.error);
    check(contains(r.output, "先调用天气 API"), "返回的是技能正文", r.output);
}

void testSkillToolErrors() {
    agent::infra::AgentContext ctx;
    agent::infra::ToolCall tc;
    tc.name = "skill";
    tc.arguments_json = "{\"name\":\"no-such-skill\"}";
    const agent::infra::ToolResult r1 = agent::infra::builtin::skill::run(ctx, tc);
    check(!r1.ok, "读不存在的技能报错");
    check(contains(r1.error, "weather"), "报错里列出可用技能", r1.error);

    agent::infra::ToolCall tc2;
    tc2.name = "skill";
    tc2.arguments_json = "{}";
    const agent::infra::ToolResult r2 = agent::infra::builtin::skill::run(ctx, tc2);
    check(!r2.ok, "缺 name 参数报错");
}

// --- 4. prompt 占位符 ---
void testPromptBlock() {
    agent::PromptBuilder pb;
    pb.addAgentPrompt("HEAD\n{skills_block}\nTAIL");
    agent::PromptInput in;
    const std::string sys = pb.buildSystem(in);
    check(contains(sys, "HEAD") && contains(sys, "TAIL"), "skills_block 占位符被替换");
    check(contains(sys, "weather"), "渲染含技能名", sys);
}

// --- 4. 超长正文按 UTF-8 边界截断 ---
void testTruncate() {
    const std::string storage = agent::infra::skill::SkillStore::skillsDir();
    std::string body = "# 大技能\n";
    while (body.size() < 70000) body += "中文字符测试内容。";
    writeFile(storage + "/big/SKILL.md", body);
    agent::infra::AgentContext ctx;
    agent::infra::ToolCall tc;
    tc.name = "skill";
    tc.arguments_json = "{\"name\":\"big\"}";
    const agent::infra::ToolResult r = agent::infra::builtin::skill::run(ctx, tc);
    check(r.ok, "超长技能读取成功", r.error);
    check(r.output.size() < body.size(), "超长正文被截短", std::to_string(r.output.size()));
    check(r.output.find("已截断") != std::string::npos, "截断有标注");
    check(memoc::util::isValidUtf8(r.output), "截断后仍是合法 UTF-8（没切半个汉字）");
}

/// --- 商店搜索结果解析（官方 CLI 的 search --json 输出）---
void testStoreSearch() {
    const std::string sample =
        "{\"query\": \"json\", \"count\": 3, \"results\": ["
        "{\"slug\": \"@clawhub_ivangdavila/json\", \"publicSlug\": \"json\", \"name\": \"JSON\","
        " \"description\": \"Work with JSON data structures.\\n熟练处理 JSON\","
        " \"version\": \"1.0.0\", \"source\": \"community\","
        " \"namespace\": {\"canonicalName\": \"@clawhub_ivangdavila\", \"handle\": \"clawhub_ivangdavila\"}},"
        "{\"slug\": \"@ns2/canvas\", \"name\": \"Canvas\", \"description\": \"d2\","
        " \"version\": \"2.0.0\", \"source\": \"enterprise\","
        " \"namespace\": {\"canonicalName\": \"@ns2\"}},"
        "{\"slug\": \"@ns3/plain\", \"name\": \"Plain\", \"description\": \"p\","
        " \"version\": \"3.0.0\", \"source\": \"community\"}], \"warnings\": []}";
    std::vector<agent::infra::skill::StoreHit> hits;
    check(agent::infra::skill::parseStoreHits(sample, &hits), "商店搜索 JSON 解析成功");
    check(hits.size() == 3, "解析出 3 条商店结果", std::to_string(hits.size()));
    if (hits.size() >= 3) {
        check(hits[0].slug == "@clawhub_ivangdavila/json", "第 1 条的 slug 是 @命名空间/名字", hits[0].slug);
        check(hits[0].name == "JSON" && hits[0].version == "1.0.0", "第 1 条的展示名与版本正确");
        check(hits[0].source == "community", "第 1 条的来源正确");
        check(hits[0].ns == "clawhub_ivangdavila", "第 1 条的分类取 namespace.handle", hits[0].ns);
        check(hits[1].slug == "@ns2/canvas" && hits[1].version == "2.0.0", "第 2 条的 slug 与版本正确");
        check(hits[1].ns == "ns2", "没有 handle 时分类回退到 canonicalName", hits[1].ns);
        check(hits[2].ns.empty(), "没有 namespace 字段时分类留空");
    }
    std::vector<agent::infra::skill::StoreHit> noisy;
    const bool noisyOk = agent::infra::skill::parseStoreHits("checking update...\n" + sample, &noisy);
    check(noisyOk && noisy.size() == 3, "JSON 前面有提示行也能解析");
    std::vector<agent::infra::skill::StoreHit> bad;
    check(!agent::infra::skill::parseStoreHits("not json at all", &bad), "非 JSON 输入解析失败（退回文本）");
    check(bad.empty(), "解析失败时不产出条目");
    std::vector<agent::infra::skill::StoreHit> noRes;
    check(!agent::infra::skill::parseStoreHits("{\"query\":\"x\"}", &noRes), "缺 results 字段解析失败");
}

}  // namespace

int main() {
    const std::string tmp =
        (fs::temp_directory_path() / ("memoc_skill_test_" +
                                      std::to_string(static_cast<long long>(::time(nullptr)))))
            .string();
    const std::string storage = tmp + "/workspace";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(storage, ec);
#ifdef _WIN32
    _putenv_s("MEMOC_STORAGE_ROOT", storage.c_str());
#endif
    setupSkills(storage);

    testIndex(storage);
    testNameMatching();
    testSlugParse();
    testListBlock();
    testSkillTool();
    testSkillToolErrors();
    testPromptBlock();
    testStoreSearch();

    // 5. 删掉技能目录后清单为空（不留幽灵条目）。
    fs::remove_all(fs::path(storage) / "skills", ec);
    const std::string block = agent::infra::skill::SkillStore::instance().listBlock();
    check(block.empty(), "技能目录清空后清单为空", block);

    testTruncate();

    std::printf("============\n");
    std::printf("Total: %d/%d\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
