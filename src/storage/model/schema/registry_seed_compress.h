// registry_seed_compress.h —— 上下文压缩段的配置种子（base_config 的 compress.*）
// 🔴 这一段是**本机全局配置**（base_config），不是 agent 行为配置（agent_config）：
//    压缩什么时候触发、压不压，是全局策略，不该绑死在某个 agent 机制文件里。
#pragma once

namespace agent::storage::model::schema {

inline constexpr const char* kRegistrySeedCompress = R"SQL(
-- 上下文压缩总开关（1=开，0=关）。
INSERT OR IGNORE INTO base_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('compress', '上下文压缩总开关（1=开，0=关）', 'enabled', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 触发压缩的**上下文占用比例**（百分比，相对模型 context_window）。
-- 🔴 这个值**只有一个用途**：判断「要不要压缩」。别处一律不许拿它当别的比例用。
INSERT OR IGNORE INTO base_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('compress', '触发压缩的上下文占用比例（%，相对模型 context_window）', 'threshold_ratio', '50',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
)SQL";

}  // namespace agent::storage::model::schema
