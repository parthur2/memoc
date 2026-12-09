// product/bridge/tool_config_loader.cpp —— 读工具相关配置 → AgentContext
#include "storage/product/bridge/tool_config_loader.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/config/config_store.h"

#include <string>

namespace agent::storage::product::bridge {

namespace {

constexpr const char* kResultKeypath = "agent.tool.result";
constexpr const char* kFileKeypath = "agent.tool.file";

/// 取 style 枚举值（非法值回落 xml）。
/// 参数：cs = 配置存储；out = 出参。
void readStyle(agent::storage::product::ConfigStore& cs, std::string* out) {
    const std::string style = cs.getStr(agent::storage::model::entity::CfgTable::Agent,
                                         kResultKeypath, "style", "xml", nullptr,
                                         "result.style");
    *out = (style == "plain") ? "plain" : "xml";
}

}  // namespace

bool loadToolConfig(agent::infra::AgentContext* ctx, std::string* err) {
    if (!ctx) { if (err) *err = "ctx null"; return false; }
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    auto& cs = st.configs();
    using agent::storage::model::entity::CfgTable;
    // 结果信封：形态（开关/样式/上限/截断策略/声明）。
    ctx->tool_envelope_enabled = cs.getBool(CfgTable::Agent, kResultKeypath, "enabled", true,
                                            nullptr, "result.enabled");
    readStyle(cs, &ctx->tool_envelope_style);
    ctx->tool_envelope_max_output_bytes =
        (long long)cs.getInt(CfgTable::Agent, kResultKeypath, "max_output_kb", 0, nullptr,
                             "result.max_output_kb") * 1024;
    ctx->tool_envelope_head_tail = cs.getBool(CfgTable::Agent, kResultKeypath, "head_tail", true,
                                              nullptr, "result.head_tail");
    ctx->tool_envelope_note = cs.getBool(CfgTable::Agent, kResultKeypath, "note", true,
                                         nullptr, "result.note");
    // file_read 读上限（KB → 字节）。🔴 以前这个值只存在 Settings 里、**从没灌进 ctx**
    // ⇒ 工具层永远拿到 0 ⇒ 读上限形同虚设（超大文件整份进 prompt）。
    ctx->read_max_chars = cs.getInt(CfgTable::Agent, kFileKeypath, "read_max_chars_kb", 256,
                                    nullptr, "file.read_max_chars_kb") * 1024;
    return true;
}

}  // namespace agent::storage::product::bridge
