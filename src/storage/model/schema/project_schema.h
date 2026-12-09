// model/schema/project_schema.h —— project.db DDL 真源（7 张会话表 + project 表）
// 改 DDL 必须同步改 ProjectDb::init 迁移逻辑。
#pragma once

namespace agent::storage::model::schema {

inline constexpr int kProjectSchemaVersion = 19;

inline constexpr const char* kProjectDdl = R"SQL(
CREATE TABLE IF NOT EXISTS project (
  project_id     INTEGER PRIMARY KEY,
  path           TEXT    NOT NULL,
  display_name   TEXT    NOT NULL,
  session_count  INTEGER NOT NULL DEFAULT 0,
  last_update_at INTEGER NOT NULL,
  created_at     INTEGER NOT NULL,
  schema_version INTEGER NOT NULL DEFAULT 1
);
CREATE TABLE IF NOT EXISTS conversationlist (
  conv_id        INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  conversationId TEXT    NOT NULL UNIQUE,
  title          TEXT    NOT NULL DEFAULT '',
  config         TEXT    NOT NULL DEFAULT '{}',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  parent_id      INTEGER NOT NULL DEFAULT 0,
  is_delete      INTEGER NOT NULL DEFAULT 0,
  status         INTEGER NOT NULL DEFAULT 0 CHECK(status IN (0,1,2))
);
CREATE INDEX IF NOT EXISTS idx_convlist_proj ON conversationlist(project_id, is_delete, lastupdate DESC);
CREATE INDEX IF NOT EXISTS idx_convlist_parent ON conversationlist(parent_id);
CREATE TABLE IF NOT EXISTS messagelist (
  msg_id         INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  model_id       TEXT    NOT NULL DEFAULT '',
  agent_id       INTEGER NOT NULL DEFAULT 0,
  conv_id        INTEGER NOT NULL,
  message        TEXT    NOT NULL,
  summary        TEXT    NOT NULL DEFAULT '',
  tasksteps      TEXT    NOT NULL DEFAULT '',
  result_summary TEXT    NOT NULL DEFAULT '',
  result         TEXT    NOT NULL DEFAULT '',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  runstatus      INTEGER NOT NULL DEFAULT 0 CHECK(runstatus IN (0,1,2)),
  file_changes   TEXT    NOT NULL DEFAULT '[]',
  usage_tokens   INTEGER NOT NULL DEFAULT 0,
  performtk      REAL    NOT NULL DEFAULT 0,
  errordata      TEXT    NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_msglist_conv ON messagelist(conv_id, msg_id);
-- 🔴 列名口径：全库统一「表名_字段名」风格（conv_id / msg_id / round_id / toolcall_id / msgqueue_id）。
--    messagelist 没有「按消息查」的外键列（历史遗留的 idx_msglist_msg 早已删除）⇒ 无需 msg 索引。
CREATE TABLE IF NOT EXISTS subagentlist (
  subid          INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  modelid        INTEGER NOT NULL DEFAULT 0,
  agent_id       INTEGER NOT NULL DEFAULT 0,
  conv_id        INTEGER NOT NULL,
  msg_id         INTEGER NOT NULL DEFAULT 0,
  title          TEXT    NOT NULL DEFAULT '',
  message        TEXT    NOT NULL,
  summary        TEXT    NOT NULL DEFAULT '',
  result         TEXT    NOT NULL DEFAULT '',
  result_summary TEXT    NOT NULL DEFAULT '',
  mtype          INTEGER NOT NULL DEFAULT 0,
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  usage_tokens   INTEGER NOT NULL DEFAULT 0,
  performtk      REAL    NOT NULL DEFAULT 0,
  tasksteps      TEXT    NOT NULL DEFAULT '',
  errordata      TEXT    NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_subagent_conv ON subagentlist(conv_id, subid);
-- roundlist.insert_msg = 用户「插入」的消息原文（并入本轮上下文的补充信息），空串 = 本轮无插入。
CREATE TABLE IF NOT EXISTS roundlist (
  round_id       INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  conv_id        INTEGER NOT NULL,
  subid          INTEGER NOT NULL DEFAULT 0,
  msg_id         INTEGER NOT NULL DEFAULT 0,
  round_no       INTEGER NOT NULL DEFAULT 0,
  rtype          INTEGER NOT NULL DEFAULT 0,
  model_id       TEXT    NOT NULL DEFAULT '',
  systemmsg      TEXT    NOT NULL DEFAULT '',
  usermsg        TEXT    NOT NULL DEFAULT '',
  insert_msg     TEXT    NOT NULL DEFAULT '',
  compressed_ctx TEXT    NOT NULL DEFAULT '',
  error          TEXT    NOT NULL DEFAULT '',
  think          TEXT    NOT NULL DEFAULT '',
  content        TEXT    NOT NULL DEFAULT '',
  toolcalls      TEXT    NOT NULL DEFAULT '',
  section        TEXT    NOT NULL DEFAULT '',
  usage          TEXT    NOT NULL DEFAULT '',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  usage_tokens   INTEGER NOT NULL DEFAULT 0,
  performtk      REAL    NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_round_conv ON roundlist(conv_id, subid, round_id);
CREATE INDEX IF NOT EXISTS idx_round_msg  ON roundlist(msg_id);
-- 🔴 round_no = **会话累计轮号**（= ctx.round_id = toolcalls.roundid = uipc 事件 r）。
--    轮次行的业务键是 (conv_id, subid, round_no, rtype)，**不是** round_id（round_id 是项目内全局自增 PK，
--    第 2 个会话起就与轮号错位 ⇒ 用 round_id 当轮键会把正文/思考写到别的会话的行上）。
--    本表所有读写一律按业务键寻址；round_id 只作为 ensure 的返回值出现，不参与寻址。
-- 🔴 rtype = **行类型**：0 = 普通轮（一次 LLM 调用）；1 = 压缩标签行（内部机制压缩过一次）。
--    压缩行与它所属的普通轮**同号同键前缀**（同 conv_id/subid/round_no）⇒ 靠 rtype 区分，
--    所有按业务键寻址的语句必须带 rtype 条件（普通轮带 rtype=0，压缩行带 rtype=1），
--    漏带就会把普通轮的正文/思考写进压缩行（或反过来覆盖压缩行）。
-- ⚠ idx_round_no **不能写在这里**：DDL 在补列（ALTER ADD COLUMN）**之前**跑，
--    老库此刻还没有 round_no 列 ⇒ 这条语句会报错并中断后面的建表/建索引。
--    索引统一放 kProjectIndexAdditions，在补列之后建（新库老库都覆盖）。
CREATE TABLE IF NOT EXISTS toolcalls (
  toolcall_id   INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  msg_id        INTEGER NOT NULL DEFAULT 0,
  roundid       INTEGER NOT NULL DEFAULT 0,
  tool_name     TEXT    NOT NULL DEFAULT '',
  input         TEXT    NOT NULL DEFAULT '',
  output        TEXT    NOT NULL DEFAULT '',
  createtime    INTEGER NOT NULL,
  durations_ms  INTEGER NOT NULL DEFAULT 0,
  status        TEXT    NOT NULL DEFAULT 'done' CHECK(status IN ('done','error')),
  errormsg      TEXT    NOT NULL DEFAULT '',
  -- 🔴 tag = 本次调用的短唯一标签（去重键）：与实时事件带的是同一个标签 ⇒ 前端按标签去重。
  tag           TEXT    NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_tool_conv  ON toolcalls(conv_id, toolcall_id);
CREATE INDEX IF NOT EXISTS idx_tool_round ON toolcalls(roundid);
CREATE INDEX IF NOT EXISTS idx_tool_msg   ON toolcalls(msg_id);
CREATE TABLE IF NOT EXISTS oplogs (
  oplog_id      INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  msg_id        INTEGER NOT NULL DEFAULT 0,
  roundid       INTEGER NOT NULL DEFAULT 0,
  logtype       TEXT    NOT NULL DEFAULT 'info',
  content       TEXT    NOT NULL DEFAULT '',
  createtime    INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_oplog_conv ON oplogs(conv_id, oplog_id);
CREATE INDEX IF NOT EXISTS idx_oplog_round ON oplogs(roundid);
CREATE INDEX IF NOT EXISTS idx_oplog_msg   ON oplogs(msg_id);
CREATE INDEX IF NOT EXISTS idx_oplog_proj  ON oplogs(project_id);
-- messagequeuelist = 会话级用户消息队列。mid = registry.db models.mid（模型行自增主键）；
--   msgtype = 1（用户对话级专用，本期只实现 1）；msgflag = 0 普通排队待发 / 1 插入模式（并入下一轮作为补充信息）；
--   sort = 会话内入队顺序（不插队）；createts / lastupdate = 毫秒时间戳。
CREATE TABLE IF NOT EXISTS messagequeuelist (
  msgqueue_id   INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  mid           INTEGER NOT NULL DEFAULT 0,
  msgtype       INTEGER NOT NULL DEFAULT 1,
  msgflag       INTEGER NOT NULL DEFAULT 0,
  message       TEXT    NOT NULL DEFAULT '',
  createts      INTEGER NOT NULL,
  lastupdate    INTEGER NOT NULL,
  sort          INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_msgqueue_conv ON messagequeuelist(conv_id, sort, msgqueue_id);
)SQL";

// 老库补列(新库走上面的 DDL 直接建齐,不用补)。
// 🔴 上面的 DDL 全是 CREATE TABLE IF NOT EXISTS —— 已存在的表**不会**自动长出新列,
//    老库必须走一次 ALTER TABLE 补齐,否则新列写入直接报 "no such column"。
// 表名 / 列名 / 列定义都是数据:加列只改这张表,不动 C++。
struct ColumnAddition {
    const char* table;
    const char* column;
    const char* decl;
};

inline constexpr ColumnAddition kProjectColumnAdditions[] = {
    {"roundlist", "toolcalls", "TEXT NOT NULL DEFAULT ''"},
    {"roundlist", "section",   "TEXT NOT NULL DEFAULT ''"},
    // 🔴 轮次行的业务键列（会话累计轮号）。老库补 0 ⇒ 读侧回落「会话内行序」推断。
    {"roundlist", "round_no",  "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 本轮 token 用量明细（JSON）。老库补空串 ⇒ 读侧按「无 usage 明细」处理，不编数。
    {"roundlist", "usage",     "TEXT NOT NULL DEFAULT ''"},
    // 🔴 压缩后实际发给模型的上下文（内部机制压缩过才有；没压 = 空串）。
    //    老库补空串 ⇒ 读侧按「未压缩」处理，不编数。
    {"roundlist", "compressed_ctx", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 本轮错误信息（LLM 调用失败 / 连续无完成信号 / guard 中断等异常）。
    //    老库补空串 ⇒ 读侧按「本轮无错误」处理（历史轮的错误无法追溯，属既有事实，不编数）。
    {"roundlist", "error", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 工具失败原因。历史 SQL 现在要 SELECT 它 ⇒ 早于该列的老库必须补，否则整条日志查询报错。
    {"toolcalls", "errormsg",  "TEXT NOT NULL DEFAULT ''"},
    // 🔴 工具调用的短唯一标签（去重键）：与实时事件里同一个标签 ⇒ 前端按标签去重，
    //    一次工具调用只出一张卡。老库补空串 ⇒ 读侧按「无标签」处理（历史行不编标签）。
    {"toolcalls", "tag",        "TEXT NOT NULL DEFAULT ''"},
    // 🔴 用户「插入」的消息原文（并入本轮上下文的补充信息）。老库补空串 ⇒ 读侧按「本轮无插入」处理。
    {"roundlist", "insert_msg", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 行类型：0 = 普通轮 / 1 = 压缩标签行。老库补 0 ⇒ 读侧按「全是普通轮」处理，
    //    历史行的口径完全不变（普通轮的所有寻址条件都带 rtype=0 ⇒ 与补列前行为逐条相同）。
    {"roundlist", "rtype", "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 工具调用归属的子 Agent（0 = 主会话 / >0 = 子 Agent 的 subid）。
    //    老库补 0 ⇒ 读侧按「全是主会话的工具调用」处理，与补列前口径逐条相同。
    {"toolcalls", "subid", "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 子 Agent 运行状态：0 = 已创建 / 1 = 运行中 / 2 = 已完成 / 3 = 失败 / 4 = 已中断可恢复。
    //    老库补 0 ⇒ 读侧按「已创建」处理（历史子 Agent 行没有状态可言，不编状态）。
    {"subagentlist", "runstatus", "INTEGER NOT NULL DEFAULT 0 CHECK(runstatus IN (0,1,2,3,4))"},
    // 🔴 子 Agent 失败原因。老库补空串 ⇒ 读侧按「无错误」处理。
    {"subagentlist", "errormsg", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 子 Agent 的文件改动清单（<changelist> XML 原文）。老库补空串 ⇒ 读侧按「无改动」处理。
    {"subagentlist", "file_changes", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 子 Agent 归属的父消息（= messagelist.msg_id；0 = 还没归属到消息）。
    //    老库补 0 ⇒ 读侧按「未归属」处理（老行仍可用父调度调用反查归属，不丢数据）。
    {"subagentlist", "msg_id", "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 子 Agent 各轮的 token 合计（失败/中断也算 —— 烧掉的成本不能丢）。
    //    老库补 0 ⇒ 读侧按「没有用量」处理，不编数。
    {"subagentlist", "usage_tokens", "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 子 Agent 各轮 performtk 的平均值（token/秒；口径同 messagelist.performtk）。
    //    老库补 0 ⇒ 读侧按「没有速度」处理。
    {"subagentlist", "performtk", "REAL NOT NULL DEFAULT 0"},
    // 🔴 子 Agent 自报的任务步骤清单（<section tp=tasksteps> 原文）。
    //    老库补空串 ⇒ 读侧按「没有步骤清单」处理。
    {"subagentlist", "tasksteps", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 **错误明细**（用户 2026-11-01 要求）：凡是报错级的错误都在这里存一份
    //    —— 错误原因 + 错误所属模块（JSON 原文）。老库补空串 ⇒ 读侧按「无错误明细」处理。
    {"messagelist", "errordata", "TEXT NOT NULL DEFAULT ''"},
    {"subagentlist", "errordata", "TEXT NOT NULL DEFAULT ''"},
    // 🔴 **派生方式**：0 = 未知/老数据 / 1 = 串行（agent_invoke 派生）/ 2 = 并行（agent_spawn 派生）。
    //    老库补 0 ⇒ 读侧按「未知」处理，用 toolcalls 出参反推兜底（不编数据）。
    {"subagentlist", "launch_kind", "INTEGER NOT NULL DEFAULT 0"},
    // 🔴 **重开血缘**：0 = 这一行是原始 spawn 出来的；>0 = 这一行是从那个 subid 重开出来的。
    //    老库补 0 ⇒ 读侧按「原始 spawn」处理（老 resume 复用同一 subid、不新建行 ⇒ 0 是事实，不是未知）。
    {"subagentlist", "resumed_from", "INTEGER NOT NULL DEFAULT 0"},
};

// 老库删列（新库走上面的 DDL 直接建齐，不用删）。
// 🔴 prompt_ctx = 历史遗留的上下文列，源码已无任何读写 ⇒ 彻底删除。
//    表名 / 列名都是数据：加删列只改这张表，不动 C++。
struct ColumnDrop {
    const char* table;
    const char* column;
};

inline constexpr ColumnDrop kProjectColumnDrops[] = {
    {"roundlist", "prompt_ctx"},
};

// 老库**改列名**（新库走上面的 DDL 直接建齐，不用改）。
// 🔴 需求：全库列名统一成「表名_字段名」风格（conv_id / msg_id / round_id / toolcall_id / msgqueue_id），
//    避免同一个 "id" 在不同表里含义不同、沟通时对不上。
//    用 ALTER TABLE … RENAME COLUMN（SQLite ≥ 3.25）而不是「删列+加列」——
//    后者会**丢数据**（老行的新列全是默认值）⇒ 老库的历史会话/消息/轮次会全废。
//    改名后 SQLite 会自动同步索引定义与 sqlite_master 里的 DDL 文本。
struct ColumnRename {
    const char* table;
    const char* from;
    const char* to;
};

inline constexpr ColumnRename kProjectColumnRenames[] = {
    {"conversationlist", "id",       "conv_id"},
    {"messagelist",      "id",       "msg_id"},
    {"messagelist",      "convId",   "conv_id"},
    {"messagequeuelist", "id",       "msgqueue_id"},
    {"messagequeuelist", "convId",   "conv_id"},
    {"oplogs",           "id",       "oplog_id"},
    {"oplogs",           "convId",   "conv_id"},
    {"oplogs",           "messageId", "msg_id"},
    {"roundlist",        "id",       "round_id"},
    {"roundlist",        "convId",   "conv_id"},
    {"roundlist",        "messageId", "msg_id"},
    {"toolcalls",        "id",       "toolcall_id"},
    {"toolcalls",        "convId",   "conv_id"},
    {"toolcalls",        "messageId", "msg_id"},
    {"subagentlist",     "convId",   "conv_id"},
};

// 补列**之后**再建索引：索引语句里若引用刚补的列，放进 DDL 会因「列还不存在」而报错，
// 并连带中断 DDL 里后面的建表/建索引语句 ⇒ 老库直接打不开（项目库 open 失败 ⇒ 会话建不出来）。
// 表名 / 索引语句都是数据:加索引只改这张表,不动 C++。
struct IndexAddition {
    const char* table;
    const char* sql;
};

inline constexpr IndexAddition kProjectIndexAdditions[] = {
    // 子 Agent 按父消息查（消息详情页「这条消息派了哪些子 Agent」）
    {"subagentlist",
     "CREATE INDEX IF NOT EXISTS idx_subagent_msg ON subagentlist(msg_id, subid)"},
    // 轮次行业务键索引：(会话, 子 agent, 轮号)
    {"roundlist",
     "CREATE INDEX IF NOT EXISTS idx_round_no ON roundlist(conv_id, subid, round_no)"},
    // 🔴 业务键含 rtype 后的完整索引：(会话, 子 agent, 轮号, 行类型)
    //    压缩行与普通轮同号 ⇒ 寻址必须带上行类型，否则命中两行。
    {"roundlist",
     "CREATE INDEX IF NOT EXISTS idx_round_no_type ON roundlist(conv_id, subid, round_no, rtype)"},
    // 🔴 告警/日志页索引：(会话, 级别, 时刻) —— 「警告/错误」页签按级别取、按时刻排序。
    //    旧的 idx_oplog_conv 只有 (conv_id, oplog_id)，按 logtype 过滤要全表扫该会话的所有日志行。
    {"oplogs",
     "CREATE INDEX IF NOT EXISTS idx_oplog_conv_type ON oplogs(conv_id, logtype, createtime)"},
    // 🔴 工具调用索引：(会话, 子 agent, 轮号) —— 按轮取工具卡时必须带上子 Agent 维度，
    //    否则主会话与子 Agent 的同轮号工具行会互相命中。
    {"toolcalls",
     "CREATE INDEX IF NOT EXISTS idx_tool_conv_sub_round ON toolcalls(conv_id, subid, roundid)"},
    // 🔴 重开血缘反查索引：(会话, 从哪个 subid 重开的) ——
    //    「这个子 Agent 已经被重开过吗」要按 resumed_from 反查目标行，没有索引就是全表扫。
    {"subagentlist",
     "CREATE INDEX IF NOT EXISTS idx_subagent_resumed ON subagentlist(conv_id, resumed_from)"},
};

// 老会话 config 迁移的**规则**（数据）：config JSON 里
//   "agent_name":"default" ⇒ "agent_id":N（N = registry.db.agentlist 的 id）。
// 🔴 需求：会话的 agent 归属改存**数字 id**（跨库引用 registry.db.agentlist）⇒ 老库必须迁移。
//    查不到名字 ⇒ 落 0（**不编 id**）；已有 agent_id 键的行跳过（幂等）。
struct ConfigAgentMigration {
    const char* old_key;   ///< 旧键名（"agent_name"）
    const char* new_key;   ///< 新键名（"agent_id"）
};

inline constexpr ConfigAgentMigration kConfigAgentMigration = {"agent_name", "agent_id"};

}  // namespace agent::storage::model::schema
