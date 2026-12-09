// model/schema/registry_schema.h —— registry.db DDL 真源
// 改 DDL 必须同步改 RegistryDb::init 建表迁移逻辑；大体量的配置种子按域拆到
// registry_seed_web.h / registry_seed_result.h（避免本文件超 30KB）。
#pragma once

#include "storage/model/schema/registry_seed_web.h"
#include "storage/model/schema/registry_seed_result.h"
#include "storage/model/schema/registry_seed_round.h"

namespace agent::storage::model::schema {

inline constexpr int kSchemaVersion = 7;
inline constexpr long long kDefaultWorkspaceId = 1;
// 提示日志容量上限（行数）：写入超过这个数就自动删最旧的（保留最新 N 条）。
// 可在 base_config 的 ui.toast_log.max_rows 覆盖（种子默认 = 本值）。
inline constexpr int kToastLogMaxRows = 10000;

inline constexpr const char* kRegistryDdl = R"SQL(
CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS workspaces (
  workspace_id INTEGER PRIMARY KEY AUTOINCREMENT,
  name         TEXT    NOT NULL UNIQUE,
  sort_order   INTEGER NOT NULL DEFAULT 0,
  created_at   INTEGER NOT NULL,
  last_open_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS projectlist (
  project_id     INTEGER PRIMARY KEY AUTOINCREMENT,
  workspace_id   INTEGER NOT NULL DEFAULT 1,
  path           TEXT    NOT NULL UNIQUE,
  path_key       TEXT    NOT NULL UNIQUE,
  display_name   TEXT    NOT NULL,
  root_dir       TEXT    NOT NULL,
  session_count  INTEGER NOT NULL DEFAULT 0,
  created_at     INTEGER NOT NULL,
  last_open_at   INTEGER NOT NULL,
  last_session_at INTEGER,
  missing        INTEGER NOT NULL DEFAULT 0,
  FOREIGN KEY(workspace_id) REFERENCES workspaces(workspace_id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS idx_projectlist_recent ON projectlist(last_open_at DESC);
CREATE INDEX IF NOT EXISTS idx_projectlist_name   ON projectlist(display_name, project_id);
CREATE INDEX IF NOT EXISTS idx_projectlist_ws     ON projectlist(workspace_id, last_open_at DESC);
CREATE TABLE IF NOT EXISTS providers (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  name         TEXT    NOT NULL UNIQUE,
  display_name TEXT    NOT NULL,
  icon         TEXT,
  api_type     TEXT    NOT NULL DEFAULT 'openai',
  base_url     TEXT,
  api_key      TEXT,
  api_format   TEXT    NOT NULL DEFAULT 'chat_completions',
  status       INTEGER NOT NULL DEFAULT 1,
  sort_order   INTEGER NOT NULL DEFAULT 0,
  extra        TEXT    NOT NULL DEFAULT '{}',
  created_at   INTEGER NOT NULL,
  updated_at   INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS api_endpoints (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  provider_id  INTEGER NOT NULL REFERENCES providers(id) ON DELETE CASCADE,
  path         TEXT    NOT NULL,
  label        TEXT    NOT NULL DEFAULT '',
  api_type     TEXT    NOT NULL DEFAULT 'openai',
  is_default   INTEGER NOT NULL DEFAULT 0,
  status       INTEGER NOT NULL DEFAULT 1,
  sort_order   INTEGER NOT NULL DEFAULT 0,
  UNIQUE(provider_id, path)
);
CREATE TABLE IF NOT EXISTS models (
  mid             INTEGER PRIMARY KEY AUTOINCREMENT,
  provider_id      INTEGER NOT NULL REFERENCES providers(id) ON DELETE CASCADE,
  model_id         TEXT    NOT NULL,
  display_name     TEXT,
  model_type       TEXT    NOT NULL DEFAULT 'text',
  is_default       INTEGER NOT NULL DEFAULT 0,
  status           INTEGER NOT NULL DEFAULT 1,
  context_window   INTEGER,
  max_output       INTEGER,
  pricing          TEXT    NOT NULL DEFAULT '{}',
  extra            TEXT    NOT NULL DEFAULT '{}',
  sort_order       INTEGER NOT NULL DEFAULT 0,
  created_at       INTEGER NOT NULL,
  updated_at       INTEGER NOT NULL,
  UNIQUE(provider_id, model_id)
);
UPDATE models SET is_default=0 WHERE is_default=1 AND mid NOT IN
  (SELECT mid FROM models WHERE is_default=1 ORDER BY sort_order, mid LIMIT 1);
CREATE UNIQUE INDEX IF NOT EXISTS ux_models_default ON models(is_default) WHERE is_default=1;
CREATE TABLE IF NOT EXISTS base_config (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  keypath    TEXT    NOT NULL,
  "desc"     TEXT    NOT NULL DEFAULT '',
  keyname    TEXT    NOT NULL,
  val        TEXT    NOT NULL DEFAULT '',
  createtime INTEGER NOT NULL,
  lastupdate INTEGER NOT NULL,
  UNIQUE(keypath, keyname)
);
CREATE TABLE IF NOT EXISTS agent_config (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  keypath    TEXT    NOT NULL,
  "desc"     TEXT    NOT NULL DEFAULT '',
  keyname    TEXT    NOT NULL,
  val        TEXT    NOT NULL DEFAULT '',
  createtime INTEGER NOT NULL,
  lastupdate INTEGER NOT NULL,
  UNIQUE(keypath, keyname)
);
CREATE INDEX IF NOT EXISTS idx_base_config_path  ON base_config(keypath);
CREATE INDEX IF NOT EXISTS idx_agent_config_path ON agent_config(keypath);
-- agentlist = **随包部署的 Agent 定义清单**（真源 = <exeDir>/.memoc/agent/*.yaml）。
--   agent_id     —— 自增主键；project.db 的 conversationlist.config.agent_id 与
--                   messagelist.agent_id 都指向它（**数字 id**，不是名字字符串）。
--   agent_name   —— **文件名**（不含扩展名），如 scheduler / worker / compress；唯一 ⇒ 可按名字反查 id。
--   display_name —— 界面显示名（取 yaml 内的 `name:` 字段；为空则回落 agent_name）。
--   is_subagent  —— **可否作子 Agent**（0 = 只能作主 Agent / 1 = 可以派子 Agent）。
-- 🔴 表是 registry.db（全局），project.db 里的会话/消息只存 id ⇒ 换库不丢 Agent 归属。
CREATE TABLE IF NOT EXISTS agentlist (
  agent_id     INTEGER PRIMARY KEY AUTOINCREMENT,
  agent_name   TEXT    NOT NULL UNIQUE,
  display_name TEXT    NOT NULL DEFAULT '',
  is_subagent  INTEGER NOT NULL DEFAULT 0
);
-- toast_log = **界面提示与系统事件的日志表**（registry.db；全局，不按项目分库）。
--   source   —— 来源：ui（前端 toast 文案）/ render（渲染进程）/ cli；
--   category —— 分类：toast / render_crash / render_recover；
--   level    —— info / warn / error；
--   message  —— 提示正文（原样存，不改写）；
--   extra    —— 附加信息（JSON 文本；空 = 无）。
-- 🔴 为什么在这里：前端 toast 已取消显示，全部提示改落这张表供查看（CLI / 日志页）。
-- 🔴 老库不用迁移：DDL 用 CREATE TABLE IF NOT EXISTS ⇒ 每次开库都会把缺表补上。
CREATE TABLE IF NOT EXISTS toast_log (
  id       INTEGER PRIMARY KEY AUTOINCREMENT,
  ts       INTEGER NOT NULL,
  source   TEXT    NOT NULL DEFAULT '',
  category TEXT    NOT NULL DEFAULT '',
  level    TEXT    NOT NULL DEFAULT 'info',
  message  TEXT    NOT NULL,
  extra    TEXT    NOT NULL DEFAULT '{}'
);
CREATE INDEX IF NOT EXISTS idx_toast_log_ts ON toast_log(ts DESC);
)SQL";

inline constexpr const char* kRegistrySeed = R"SQL(
INSERT INTO meta(k, v) VALUES ('schema_version', '7')
  ON CONFLICT(k) DO UPDATE SET v = '7';
INSERT OR IGNORE INTO meta(k, v) VALUES ('app', 'memoc-tui');
INSERT OR IGNORE INTO workspaces(workspace_id, name, sort_order, created_at, last_open_at)
  VALUES (1, '默认', 0, CAST(strftime('%s','now') AS INTEGER)*1000,
                    CAST(strftime('%s','now') AS INTEGER)*1000);
-- 工具说明强制（agent.tool.desc 段）：模型靠 description 判断「这个命令目的是要做什么」，
-- 没有说明的工具等于黑盒。三个键都可改：
--   required  —— 是否强制工具必须有说明（1=强制 / 0=关闭检查）；
--   min_len  —— 说明的最少字符数（按 UTF-8 字符数算，不是字节数）；
--   violation —— 不合规时怎么处理：skip=不装配（模型看不到）/ error=记错误 / warn=补兜底说明。
-- 用 INSERT OR IGNORE：用户改过的值不被种子覆盖。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.desc', '工具说明强制：required/min_len/violation', 'required', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.desc', '工具说明强制：required/min_len/violation', 'min_len', '4',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.desc', '工具说明强制：required/min_len/violation', 'violation', 'skip',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 子 Agent 调度的执行者：值 = agentlist.agent_name（子 Agent 用哪个 Agent 跑）。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.agent', '子 Agent 执行者（agentlist.agent_name）', 'worker_agent', 'worker',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 子 Agent 嵌套深度上限：1 = 子 Agent 不能再往下派。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.subagent', '子 Agent 嵌套深度上限（1 = 子 Agent 不能再往下派）', 'depth', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 同时在飞的子 Agent 上限。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.subagent', '同时在飞的子 Agent 上限', 'max_concurrent', '4',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 子 Agent 重开链深度上限：1 = 原始 spawn 出来的并行子 Agent 最多被 agent_resume 重开 1 次。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.subagent', '子 Agent 重开链深度上限（1 = 原始派生的最多被重开一次）', 'resume_max_depth', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 同一轮内 LLM 调用失败的重试次数（口径 = 重试次数，不含首次请求）：3 = 最多发 4 次请求。
-- 用尽仍失败 ⇒ 本轮判失败（任务停在这一轮）。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.round', '同一轮内 LLM 调用失败的重试次数（重试次数，不含首次）', 'llm_max_retries', '3',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 同一消息（msg_id）跨轮累计的 LLM 重试上限：超过即**中断当前 agent 会话**并返回中断错误。
-- 与上面的 round 级分工：round 管「单轮重发几次」，msg 管「整条消息一共重发几次」。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.msg', '同一消息跨轮累计的 LLM 重试上限（超过即中断会话；0=不限）', 'llm_max_retries', '20',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 提示日志容量上限（行数）：写入超过这个数 ⇒ 自动删最旧的（保留最新 N 条）。
-- 用 INSERT OR IGNORE：用户改过的值不被种子覆盖
--   （agent_cli --cfg-table base --cfg-set ui.toast_log max_rows 5000）。
INSERT OR IGNORE INTO base_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('ui.toast_log', '提示日志容量上限（行数；超过自动删除最旧的）', 'max_rows', '10000',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
)SQL";

// 老库补列（新库走上面的 DDL 直接建齐，不用补）。
// 🔴 registry 的老库迁移**不走** kProjectColumnAdditions（那是 project.db 的机制）；
//    这里给 registry 一份同样的「数据表」，由 model 层逐条查 PRAGMA table_info 后补（幂等）。
struct RegistryColumnAddition {
    const char* table;
    const char* column;
    const char* decl;
};

inline constexpr RegistryColumnAddition kRegistryColumnAdditions[] = {
    {"agentlist", "is_subagent", "INTEGER NOT NULL DEFAULT 0"},
};

// 老库**改名**迁移：agent_name 'default' ⇒ 'worker'（子 Agent 的默认执行者）。
// 🔴 改名**不动 agent_id** —— 历史会话/消息靠 agent_id 归属 Agent，改 id 就全丢归属。
inline constexpr const char* kAgentNameLegacy = "default";
inline constexpr const char* kAgentNameWorker = "worker";

}  // namespace agent::storage::model::schema
