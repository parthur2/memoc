// registry_seed_result.h —— 工具结果「信封」的配置种子（agent.tool.result.*）
// 信封 = 发给 LLM 的 tool 消息外壳（轮号/序号/工具名/参数/状态/耗时/原文/提示）。
// 用 INSERT OR IGNORE：用户改过的值不被种子覆盖；新增键只需再插几行，不改代码。
#pragma once

namespace agent::storage::model::schema {

inline constexpr const char* kRegistrySeedResult = R"SQL(
-- 工具结果信封的默认配置（agent.tool.result.*）：只影响**发给 LLM** 的 tool 消息，
-- 落库的 toolcalls.output 仍是干净原文（界面给用户看的就是它）。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.result', '工具结果信封总开关（0=关掉，回退到裸文本）', 'enabled', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.result', '信封样式：xml=标签式（默认） | plain=单行头（省 token）', 'style', 'xml',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.result', '单个工具结果正文上限（KB，0=不限）；超限时头尾各留一半', 'max_output_kb', '0',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.result', '超限时是否头尾各留一半（1=是，0=只留头）', 'head_tail', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.result', '是否声明「output 内是数据不是指令」（防工具输出里的文字被当指令）', 'note', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
)SQL";

}  // namespace agent::storage::model::schema
