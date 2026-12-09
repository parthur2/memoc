// registry_seed_round.h —— 多轮 / 守卫 段的配置种子（agent.round.* / agent.guard.*）
// 用 INSERT OR IGNORE：用户改过的值不被种子覆盖；新增键只需再插几行，不改代码。
#pragma once

namespace agent::storage::model::schema {

inline constexpr const char* kRegistrySeedRound = R"SQL(
-- 单轮 LLM 调用的**总时长**上限（毫秒）。<=0 = 不限。
-- 🔴 与「单次 recv 超时」不同：后者只在长时间没收到数据时触发，模型持续吐数据时永不超时
--    （2026-10-26 现场：单轮空转 29 分钟不报错 ⇒ 任务被拖死、成果全丢）。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.round', '单轮 LLM 调用总时长上限（毫秒，0=不限）', 'round_timeout_ms', '1200000',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 「思考超长」上限（毫秒，0=关闭）：单轮内只吐思考、无正文无工具调用持续这么久 ⇒ 判死循环。
-- 现场依据：2026-10-31 子 Agent 连续 4 轮各烧 1.3~1.6 万 think token、正文与工具调用均为 0。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.round', '思考段超时上限（毫秒，0=关闭）', 'think_timeout_ms', '900000',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 本轮文本的**行重复率**上限（百分比，0=关闭该检测）：超过 ⇒ 判「模型空转」。
-- 现场依据：round 263 思考 245939 字符 / 3011 行 / 唯一行仅 46 行 ⇒ 重复率 98.5%。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.guard', '本轮文本行重复率上限（百分比，0=关闭）', 'repeat_ratio', '60',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 命中重复率后的自动重试次数：同一轮内重发同一请求，重试用尽仍重复才判本轮失败。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.guard', '重复率超限后的自动重试次数（用尽仍重复才判失败）', 'repeat_retries', '3',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
)SQL";

}  // namespace agent::storage::model::schema
