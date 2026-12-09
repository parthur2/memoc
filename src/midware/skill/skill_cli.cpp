// midware/skill/skill_cli.cpp —— skillhub CLI 调用与技能目录操作
#include "skill_cli.h"

#include "../../agent/infra/skill/skill_store.h"
#include "../../agent/infra/skill/skill_slug.h"
#include "../runtime/runtime_env.h"
#include "../../utils/process.h"
#include "../../utils/support/path_util.h"
#include "../../utils/support/text_util.h"

#include <filesystem>
#include <optional>
#include <string>

namespace midware::skill {

namespace fs = std::filesystem;

namespace {

/// CLI 最长允许跑多久（秒）——超了就杀掉整棵树，别让设置页挂住。
constexpr int kCliTimeoutSec = 60;

/// 拼一个带引号的命令行参数（路径含空格时不散）。
std::string quoteArg(const std::string& s) {
    return "\"" + s + "\"";
}

/// 跑一个子进程并收干输出；返回退出码（-1 = 起不来 / 超时）。
int runAndCollect(const std::string& exe, const std::string& args,
                  std::string* out, std::string* err) {
    proc::StartOptions opt;
    opt.join_job = true;
    opt.with_pipes = true;
    opt.tag = "memoc.skill";
    proc::Proc p = proc::StartU8(exe, args, opt);
    if (!p.pid) {
        if (err) *err = "启动失败：" + exe;
        return -1;
    }
    std::string buf;
    bool exited = false;
    unsigned long code = 0;
    for (int i = 0; i < kCliTimeoutSec * 20; ++i) {
        std::string chunk;
        while (proc::ReadFrom(p, chunk, false)) buf += chunk;
        if (proc::WaitExit(p, 50, &code)) { exited = true; break; }
    }
    std::string chunk;
    while (proc::ReadFrom(p, chunk, true, 200)) buf += chunk;
    if (!exited) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        if (err) *err = "skillhub 执行超时";
        return -1;
    }
    proc::Close(p);
    if (out) *out = buf;
    return static_cast<int>(code);
}

/// 找能跑 CLI 的解释器（bash 跑 wrapper，python3 跑 .py）；找不到返回空串。
std::string interpreterFor(const std::string& cli) {
    const bool isPy = cli.size() > 3 && cli.compare(cli.size() - 3, 3, ".py") == 0;
    const std::string tool = proc::ResolveExePath(isPy ? "python3" : "bash");
    if (tool.find('/') == std::string::npos && tool.find('\\') == std::string::npos) {
        return std::string();
    }
    return tool;
}

}  // namespace

std::string skillsDir() {
    return agent::infra::skill::SkillStore::skillsDir();
}

std::string cliPath() {
    const std::string home = runtime::userHomeDir();
    if (home.empty()) return std::string();
    const std::string wrapper = home + "/.local/bin/skillhub";
    std::error_code ec;
    if (fs::exists(memoc::util::utf8Path(wrapper), ec)) return wrapper;
    const std::string py = home + "/.skillhub/skills_store_cli.py";
    if (fs::exists(memoc::util::utf8Path(py), ec)) return py;
    return std::string();
}

int runCli(const std::vector<std::string>& args, std::string* out, std::string* err) {
    const std::string cli = cliPath();
    if (cli.empty()) {
        if (err) *err = "skillhub 未安装";
        return -1;
    }
    const std::string tool = interpreterFor(cli);
    if (tool.empty()) {
        if (err) *err = "没有可用的 bash / python3 运行时";
        return -1;
    }
    std::string argStr = quoteArg(cli);
    for (const auto& a : args) argStr += " " + quoteArg(a);
    return runAndCollect(tool, argStr, out, err);
}

int searchStore(const std::string& query, std::vector<agent::infra::skill::StoreHit>* hits,
                std::string* raw, std::string* err) {
    if (hits) hits->clear();
    std::string out;
    std::string e;
    std::vector<std::string> args;
    args.push_back("search");
    args.push_back(query);
    args.push_back("--json");
    const int rc = runCli(args, &out, &e);
    if (raw) *raw = out;
    if (rc < 0) {
        if (err) *err = e;
        return -1;
    }
    agent::infra::skill::parseStoreHits(out, hits);
    return rc;
}

int installSkill(const std::string& slug, std::string* out, std::string* err) {
    // skillhub 的搜索结果是「@命名空间/名字」形态；不带 --namespace 会落到默认源（装的不是同一个包）。
    const agent::infra::skill::SkillSlug parsed = agent::infra::skill::parseSlug(slug);
    std::vector<std::string> args;
    args.push_back("install");
    args.push_back(parsed.name);
    if (!parsed.ns.empty()) {
        args.push_back("--namespace");
        args.push_back(parsed.ns);
    }
    args.push_back("--dir");
    args.push_back(skillsDir());
    return runCli(args, out, err);
}

bool removeSkill(const std::string& name, std::string* err) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    const std::optional<agent::infra::skill::SkillEntry> e = store.find(name);
    if (!e) {
        if (err) *err = "没有这个技能：" + name;
        return false;
    }
    const std::string dir = e->dir;
    std::error_code ec;
    fs::remove_all(memoc::util::utf8Path(dir), ec);
    if (ec) {
        if (err) *err = "删除失败：" + ec.message();
        return false;
    }
    store.refresh();
    return true;
}

}  // namespace midware::skill
