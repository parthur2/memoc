// apps/agent_cli_config.cpp —— agent_cli 配置子命令的实现（读写 registry.db 配置表）
// 通用通道：agent_config / base_config 两张表，按 keypath + keyname 寻址。
#include "agent_cli_config.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/json_mini.h"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace agent_cli {

namespace {

using agent::storage::model::entity::CfgTable;
using agent::storage::product::ConfigStore;

/// 判断 keypath 是否落在前缀范围内（本身或以「前缀.」开头）。
/// 参数：path = 行的 keypath；prefix = 前缀。
bool underPrefix(const std::string& path, const std::string& prefix) {
    if (prefix.empty()) return true;
    if (path == prefix) return true;
    if (path.size() <= prefix.size()) return false;
    return path.compare(0, prefix.size(), prefix) == 0 && path[prefix.size()] == '.';
}

/// 把 JSON 标量转成字符串（对象/数组不支持，转空串）。
/// 参数：v = JSON 值。
std::string scalarToString(const json_mini::Value& v) {
    if (v.type == json_mini::Value::String) return v.str;
    if (v.type == json_mini::Value::Bool) return v.b ? "1" : "0";
    if (v.type == json_mini::Value::Number) {
        const double d = v.num;
        if (d == (double)(long long)d && d < 1e15 && d > -1e15)
            return std::to_string((long long)d);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%g", d);
        return buf;
    }
    return std::string();
}

/// 找已有配置行的说明；没有则给一句默认说明。
/// 参数：cs = 配置存储；t = 表；keypath = 配置路径；keyname = 配置名。
std::string descFor(ConfigStore& cs, CfgTable t, const std::string& keypath,
                    const std::string& keyname) {
    const auto rows = cs.listPrefix(t, keypath);
    for (const auto& r : rows) {
        if (r.keypath == keypath && r.keyname == keyname && !r.desc.empty()) return r.desc;
    }
    return "CLI 设置（agent_cli --cfg-set）";
}

/// 写一条配置（新建时补 desc，已存在则保留原 desc —— setRaw 的 ON CONFLICT 只更新 val）。
/// 参数：cs = 配置存储；t = 表；keypath = 配置路径；keyname = 配置名；val = 值；err = 错误原因。
bool writeOne(ConfigStore& cs, CfgTable t, const std::string& keypath,
              const std::string& keyname, const std::string& val, std::string* err) {
    return cs.setRaw(t, keypath, keyname, val, descFor(cs, t, keypath, keyname), err);
}

/// 读一条配置并打印值。
/// 参数：cs = 配置存储；t = 表；a = 子命令参数；err = 错误原因。
int doGet(ConfigStore& cs, CfgTable t, const CfgArgs& a, std::string* err) {
    std::string val;
    if (!cs.getRaw(t, a.keypath, a.keyname, &val)) {
        if (err) *err = "配置不存在: " + a.keypath + "." + a.keyname;
        return 4;
    }
    std::fputs(val.c_str(), stdout);
    std::fputc('\n', stdout);
    return 0;
}

/// 写一条配置。
/// 参数：cs = 配置存储；t = 表；a = 子命令参数；err = 错误原因。
int doSet(ConfigStore& cs, CfgTable t, const CfgArgs& a, std::string* err) {
    std::string e;
    if (!writeOne(cs, t, a.keypath, a.keyname, a.value, &e)) {
        if (err) *err = "写入失败: " + e;
        return 5;
    }
    std::printf("已设置 %s.%s = %s\n", a.keypath.c_str(), a.keyname.c_str(), a.value.c_str());
    return 0;
}

/// 批量写：JSON 对象的每个键 = 一个配置名。
/// 参数：cs = 配置存储；t = 表；a = 子命令参数；err = 错误原因。
int doSetJson(ConfigStore& cs, CfgTable t, const CfgArgs& a, std::string* err) {
    std::string text = a.json;
    std::error_code ec;
    if (std::filesystem::is_regular_file(text, ec)) {
        std::ifstream in(text, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    json_mini::Value obj;
    try {
        obj = json_mini::parse(text);
    } catch (const std::exception& ex) {
        if (err) *err = std::string("JSON 解析失败: ") + ex.what();
        return 5;
    }
    if (!obj.isObject() || obj.obj.empty()) {
        if (err) *err = "--cfg-set-json 需要非空 JSON 对象";
        return 5;
    }
    int n = 0;
    for (const auto& kv : obj.obj) {
        std::string e;
        if (!writeOne(cs, t, a.keypath, kv.first, scalarToString(kv.second), &e)) {
            if (err) *err = "写入失败(" + kv.first + "): " + e;
            return 5;
        }
        ++n;
    }
    std::printf("已设置 %s 下 %d 项\n", a.keypath.c_str(), n);
    return 0;
}

/// 列配置（按 keypath 前缀过滤：本身或以「前缀.」开头）。
/// 参数：cs = 配置存储；t = 表；a = 子命令参数；err = 错误原因。
int doList(ConfigStore& cs, CfgTable t, const CfgArgs& a, std::string* err) {
    const auto rows = cs.listPrefix(t, a.keypath);
    int n = 0;
    for (const auto& r : rows) {
        if (!underPrefix(r.keypath, a.keypath)) continue;
        std::printf("%s.%s = %s\n", r.keypath.c_str(), r.keyname.c_str(), r.val.c_str());
        ++n;
    }
    if (n == 0) std::printf("(无匹配配置: %s)\n", a.keypath.c_str());
    return 0;
}

/// 删一条配置。
/// 参数：cs = 配置存储；t = 表；a = 子命令参数；err = 错误原因。
int doDel(ConfigStore& cs, CfgTable t, const CfgArgs& a, std::string* err) {
    std::string e;
    if (!cs.deleteRaw(t, a.keypath, a.keyname, &e)) {
        if (err) {
            *err = e.empty() ? ("配置不存在: " + a.keypath + "." + a.keyname)
                             : ("删除失败: " + e);
        }
        return 6;
    }
    std::printf("已删除 %s.%s（该项若带种子默认值，下次开库会恢复默认值）\n",
                a.keypath.c_str(), a.keyname.c_str());
    return 0;
}

}  // namespace

bool isConfigFlag(const std::string& flag) {
    return flag == "--cfg-get" || flag == "--cfg-set" || flag == "--cfg-set-json" ||
           flag == "--cfg-list" || flag == "--cfg-del";
}

bool parseConfigCmd(const std::string& flag, const std::vector<std::string>& argv,
                    size_t* i, CfgArgs* out) {
    const size_t p = *i + 1;
    const size_t n = argv.size();
    if (flag == "--cfg-get" || flag == "--cfg-del") {
        if (p + 2 > n) {
            out->error = flag + " 需要 <keypath> <keyname>";
            return false;
        }
        out->action = (flag == "--cfg-get") ? CfgAction::Get : CfgAction::Del;
        out->keypath = argv[p];
        out->keyname = argv[p + 1];
        *i = p + 1;
        return true;
    }
    if (flag == "--cfg-set") {
        if (p + 3 > n) {
            out->error = "--cfg-set 需要 <keypath> <keyname> <value>";
            return false;
        }
        out->action = CfgAction::Set;
        out->keypath = argv[p];
        out->keyname = argv[p + 1];
        out->value = argv[p + 2];
        *i = p + 2;
        return true;
    }
    if (flag == "--cfg-set-json") {
        if (p + 2 > n) {
            out->error = "--cfg-set-json 需要 <keypath> <json 或 json 文件路径>";
            return false;
        }
        out->action = CfgAction::SetJson;
        out->keypath = argv[p];
        out->json = argv[p + 1];
        *i = p + 1;
        return true;
    }
    if (flag == "--cfg-list") {
        out->action = CfgAction::List;
        if (p < n && !argv[p].empty() && argv[p][0] != '-') {
            out->keypath = argv[p];
            *i = p;
        }
        return true;
    }
    out->error = "未知配置子命令: " + flag;
    return false;
}

int runConfigCmd(const CfgArgs& args, const std::string& storage_path, std::string* err) {
    if (args.action == CfgAction::None) {
        if (err) *err = "未指定配置子命令";
        return 1;
    }
    std::string e;
    if (!agent::storage::Storage::instance().open(storage_path, &e)) {
        if (err) *err = "存储打开失败: " + e;
        return 2;
    }
    int rc = 1;
    {
        auto& cs = agent::storage::Storage::instance().configs();
        const CfgTable t = args.base_table ? CfgTable::Base : CfgTable::Agent;
        switch (args.action) {
            case CfgAction::Get: rc = doGet(cs, t, args, err); break;
            case CfgAction::Set: rc = doSet(cs, t, args, err); break;
            case CfgAction::SetJson: rc = doSetJson(cs, t, args, err); break;
            case CfgAction::List: rc = doList(cs, t, args, err); break;
            case CfgAction::Del: rc = doDel(cs, t, args, err); break;
            default: break;
        }
    }
    agent::storage::Storage::instance().close();
    return rc;
}

std::string configUsage() {
    return "配置子命令（读写 registry.db 的配置表）：\n"
           "  --cfg-get      <keypath> <keyname>          读一条配置（只打印值）\n"
           "  --cfg-set      <keypath> <keyname> <value>  写一条配置\n"
           "  --cfg-set-json <keypath> <json|文件>        批量写（JSON 对象的键 = 配置名）\n"
           "  --cfg-list     [keypath 前缀]               列配置（不给前缀 = 全列）\n"
           "  --cfg-del      <keypath> <keyname>          删一条配置（带种子默认值的项会恢复默认）\n"
           "  --cfg-table    agent|base                    选表（默认 agent_config）\n"
           "例：agent_cli --cfg-set-json agent.tool.web.engine.mysearch mysearch.json\n"
           "     agent_cli --cfg-set agent.tool.web default_engine baidu\n";
}

}  // namespace agent_cli
