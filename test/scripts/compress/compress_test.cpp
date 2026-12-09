// compress_test.cpp —— 上下文压缩的选材/阈值/摘要替代 独立回归测试（105 项断言）。
// 被测对象：internal/compress/compress_policy + infra/prompt/message_text + support/text_util + uipc encodeCompress（零静态库依赖）。
// 覆盖：分块 / 上下文文本 / 压缩块 / 选材 / 摘要替代 / 素材 / token 估算 / 阈值 / yaml 解析 / 变量渲染 / uipc 帧。
#include "infra/prompt/message_text.h"
#include "internal/compress/compress_policy.h"
#include "internal/internal_loader.h"
#include "support/text_util.h"
#include "uipc/ui_event_encode.h"

#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name) {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "\n";
    }
}

void checkEq(long long got, long long want, const std::string& name) {
    if (got == want) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "  got=" << got << " want=" << want << "\n";
    }
}

void checkEq(const std::string& got, const std::string& want, const std::string& name) {
    if (got == want) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "  got=[" << got << "] want=[" << want << "]\n";
    }
}

using agent::infra::ContextBlock;
using agent::infra::Message;
using agent::infra::MessageRole;
using agent::infra::Request;
using agent::infra::ToolCall;
using agent::infra::ToolDef;
using agent::internal::InternalDef;
using agent::internal::compress::Plan;
using agent::internal::compress::applyRoundSummary;
using agent::internal::compress::buildRoundMaterial;
using agent::internal::compress::estimateMessagesTokens;
using agent::internal::compress::estimateRequestTokens;
using agent::internal::compress::estimateToolsTokens;
using agent::internal::compress::lastUserDemand;
using agent::internal::compress::planCompression;
using agent::internal::compress::predictedContextTokens;
using agent::internal::compress::selectCompressBlocks;
using agent::internal::loadInternalDef;
using agent::internal::renderTemplate;

Message msg(MessageRole role, const std::string& content) {
    Message m;
    m.role = role;
    m.content = content;
    return m;
}

// 一次 agent 任务的真实消息流：用户提问 → 执行轮 1（assistant + 工具）→ 执行轮 2（assistant + 两个工具）。
// 🔴 这就是真实形态：轮 = 一条 assistant + 其后跟随的 tool 消息；用户消息不归任何轮。
std::vector<Message> taskStream() {
    return {
        msg(MessageRole::System, "你是任务执行 Agent"),
        msg(MessageRole::User, "读这两个文件"),
        msg(MessageRole::Assistant, "先读 A"),
        msg(MessageRole::Tool, "目录有 a.txt"),
        msg(MessageRole::Tool, "目录有 b.txt"),
        msg(MessageRole::Assistant, "再读 B"),
        msg(MessageRole::Tool, "a.txt 内容"),
    };
}

// ---- 1. 上下文分块：轮 = 一条 assistant + 其后工具；用户消息独立成段 ----
static void testBlockSplitting() {
    const auto msgs = taskStream();
    const std::vector<ContextBlock> blocks = agent::infra::splitContextBlocks(msgs);
    checkEq(static_cast<long long>(blocks.size()), 3, "3 个块（1 用户段 + 2 轮）");
    check(blocks[0].kind == ContextBlock::KindUser, "第 1 块是用户消息（不归任何轮）");
    check(blocks[1].kind == ContextBlock::KindRound && blocks[1].begin == 2 && blocks[1].end == 5,
          "第 1 轮 = 一条 assistant + 其后 2 条工具");
    check(blocks[2].kind == ContextBlock::KindRound && blocks[2].begin == 5 && blocks[2].end == 7,
          "第 2 轮 = 一条 assistant + 其后 1 条工具");
    checkEq(static_cast<long long>(blocks[1].id), 1, "轮号从 1 开始");
    checkEq(static_cast<long long>(blocks[2].id), 2, "第 2 轮轮号 = 2");
}

// ---- 2. 上下文文本：<history>/<msg id> 用户段 + <roundlist>/<round> 轮次段 ----
static void testContextText() {
    const auto msgs = taskStream();
    const std::string text = agent::infra::buildContextText(msgs);
    check(text.find("<roundlist comment=历史轮次记录>") != std::string::npos, "轮次段包在 <roundlist> 里");
    check(text.find("</roundlist>") != std::string::npos, "<roundlist> 有结束标签");
    check(text.find("<round id=1>") != std::string::npos, "第 1 轮有 <round id=1> 标签");
    check(text.find("<round id=2>") != std::string::npos, "第 2 轮有 <round id=2> 标签");
    check(text.find("</round>") != std::string::npos, "轮有结束标签");
    check(text.find("<msg id=2 comment=用户消息>读这两个文件</msg>") != std::string::npos,
          "当前 user 渲染成 <msg id=N comment=用户消息>");
    check(text.find("<assistant comment=正文>先读 A</assistant>") != std::string::npos,
          "assistant 正文渲染成 <assistant comment=正文>");
    check(text.find("<tool comment=工具调用 >") != std::string::npos, "tool 渲染成 <tool comment=工具调用 >");
    check(text.find("你是任务执行 Agent") == std::string::npos, "system 不进上下文文本");
    // 🔴 真实库里历史提问会连着来（assistant 段是空的）⇒ 用户消息要么进 <history>、
    //    要么是当前那条（带 comment=用户消息）⇒ 不再是「连续多个 [user]」。
    std::vector<Message> hist;
    hist.push_back(msg(MessageRole::User, "上一轮提问"));
    hist.push_back(msg(MessageRole::Assistant, ""));
    hist.push_back(msg(MessageRole::User, "上上轮提问"));
    hist.push_back(msg(MessageRole::Assistant, ""));
    hist.push_back(msg(MessageRole::User, "当前提问"));
    const std::string htext = agent::infra::buildContextText(hist);
    check(htext.find("<history comment=用户的历史对话信息>") != std::string::npos,
          "历史用户消息包在 <history> 里");
    check(htext.find("\t<msg id=1>上一轮提问</msg>") != std::string::npos, "历史 user 渲染成 <msg id=N>");
    check(htext.find("\t<msg id=3>上上轮提问</msg>") != std::string::npos, "两条历史 user 都在 <history> 里");
    check(htext.find("<msg id=5 comment=用户消息>当前提问</msg>") != std::string::npos,
          "当前 user 带 comment=用户消息");
    check(htext.find("</history>") < htext.find("comment=用户消息"),
          "当前 user 排在 <history> 之后（不算历史提问）");
    check(htext.find("<assistant comment=正文></assistant>") != std::string::npos,
          "空 assistant 也渲染出标签");
}

// ---- 3. 压缩块：生成 / 解析 / 在上下文里原样输出 ----
static void testCompressedBlock() {
    const std::string block = agent::infra::makeCompressedBlock(1, 3, "【上下文摘要】\n要点一");
    check(block.find("<compressed id=1-3>") != std::string::npos, "压缩块头带覆盖的轮号区间");
    check(block.find("</compressed>") != std::string::npos, "压缩块有结束标签");
    const agent::infra::CompressedRange r = agent::infra::parseCompressedRange(block);
    check(r.valid, "压缩块轮号区间可解析");
    checkEq(static_cast<long long>(r.first), 1, "区间起始轮 = 1");
    checkEq(static_cast<long long>(r.last), 3, "区间结束轮 = 3");
    const agent::infra::CompressedRange bad = agent::infra::parseCompressedRange("普通内容");
    check(!bad.valid, "非压缩块解析不出区间");

    Message blk = msg(MessageRole::User, block);
    check(agent::infra::isCompressedBlock(blk), "压缩块可识别");
    std::vector<Message> withblk{blk, msg(MessageRole::User, "当前问题"),
                                 msg(MessageRole::Assistant, "回答")};
    const std::string text = agent::infra::buildContextText(withblk);
    check(text.find("<compressed id=1-3>") != std::string::npos, "压缩块在上下文里原样输出");
    check(text.find("<round id=4>") != std::string::npos, "压缩块之后的轮接着编号（不撞号）");
}

// ---- 4. 选材：除最后 1 轮外都压；用户消息不压 ----
static void testSelectBlocks() {
    const auto msgs = taskStream();
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    checkEq(static_cast<long long>(blocks.size()), 1, "只压第 1 轮（最后 1 轮保留原文）");
    check(blocks[0].kind == ContextBlock::KindRound && blocks[0].id == 1,
          "压的是轮 1（用户消息不进压缩集）");
    check(selectCompressBlocks({msg(MessageRole::User, "只有提问")}).empty(),
          "没有轮时不压（没有可压内容）");
    check(selectCompressBlocks({msg(MessageRole::User, "q"), msg(MessageRole::Assistant, "a")}).empty(),
          "只剩最后 1 轮时不压（压掉它 ⇒ 上下文最后一条变成 assistant 消息）");
}

// ---- 4b. 选材：已有压缩块要连同新轮一起重压（最后 1 轮仍保留） ----
static void testSelectBlocksWithOldSummary() {
    std::vector<Message> msgs;
    msgs.push_back(msg(MessageRole::User, agent::infra::makeCompressedBlock(1, 2, "旧摘要")));
    msgs.push_back(msg(MessageRole::User, "当前问题"));
    msgs.push_back(msg(MessageRole::Assistant, "回答"));
    msgs.push_back(msg(MessageRole::Tool, "工具输出"));
    msgs.push_back(msg(MessageRole::Assistant, "再答"));
    msgs.push_back(msg(MessageRole::Tool, "工具输出 2"));
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    checkEq(static_cast<long long>(blocks.size()), 2, "旧摘要块 + 第 1 轮，一起进压缩集（最后 1 轮保留）");
    check(blocks[0].kind == ContextBlock::KindCompressed, "第 1 个是旧摘要块");
    check(blocks[1].kind == ContextBlock::KindRound && blocks[1].id == 3, "第 2 个是第 1 轮（轮号接着 3）");
}

// ---- 5. 摘要替代整轮：被压的轮消失，换成一段压缩块（最后 1 轮原文保留） ----
static void testRoundSummaryApply() {
    const auto msgs = taskStream();
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    const std::vector<Message> applied = applyRoundSummary(msgs, blocks, "【上下文摘要】\n摘要正文");
    // system 在轮外（不属于任何块）⇒ 压缩后仍留在最前；用户消息也保留。
    checkEq(static_cast<long long>(applied.size()), 5,
            "第 1 轮被一段压缩块替代（system + 用户消息 + 压缩块 + 最后 1 轮 2 条）");
    check(applied[0].role == MessageRole::System, "system 消息仍在最前");
    checkEq(applied[1].content, "读这两个文件", "用户消息原样保留（当前需求不会被压掉）");
    check(agent::infra::isCompressedBlock(applied[2]), "替代物是压缩块");
    check(applied[2].content.find("<compressed id=1-1>") != std::string::npos,
          "压缩块覆盖的轮号区间正确（只压第 1 轮）");

    const std::string ctx = agent::infra::buildContextText(applied);
    check(ctx.find("目录有 a.txt") == std::string::npos, "被压轮的内容不再出现在上下文里");
    check(ctx.find("【上下文摘要】") != std::string::npos, "摘要进了上下文");
    check(ctx.find("comment=用户消息>读这两个文件") != std::string::npos, "上下文里当前需求还在");
}

// ---- 5c. 压缩后上下文最后一条不能是 assistant 消息（2026-10-25 真事故的回归钉子）----
// 真事故：压缩把**最后 1 轮**也压掉 ⇒ 上下文最后一条变成 assistant 角色的压缩块 ⇒ 模型读成
//        「把这条接着写」⇒ 不出工具调用 ⇒ finish_reason=stop ⇒ 一轮收口（两个会话各复现一次）。
static void testCompressedTailNotAssistant() {
    const auto msgs = taskStream();
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    const std::vector<Message> applied = applyRoundSummary(msgs, blocks, "【上下文摘要】\n摘要正文");
    check(!applied.empty() && applied.back().role == MessageRole::Tool,
          "压缩后最后一条是 tool 消息（模型会开新回合出工具调用）");
    check(!applied.empty() && applied.back().role != MessageRole::Assistant,
          "压缩后最后一条不是 assistant 消息（模型不会当成『续写这条』）");
    checkEq(applied.back().content, "a.txt 内容", "最后一条是最后 1 轮的工具返回（原文保留）");
}

// ---- 5b. 摘要替代后：旧摘要被新摘要顶掉，轮号区间覆盖全部历史 ----
static void testRoundSummaryReplacesOld() {
    std::vector<Message> msgs;
    msgs.push_back(msg(MessageRole::User, agent::infra::makeCompressedBlock(1, 2, "旧摘要")));
    msgs.push_back(msg(MessageRole::User, "当前问题"));
    msgs.push_back(msg(MessageRole::Assistant, "回答"));
    msgs.push_back(msg(MessageRole::Tool, "工具输出"));
    msgs.push_back(msg(MessageRole::Assistant, "再答"));
    msgs.push_back(msg(MessageRole::Tool, "工具输出 2"));
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    const std::vector<Message> applied = applyRoundSummary(msgs, blocks, "新摘要");
    checkEq(static_cast<long long>(applied.size()), 4,
            "旧摘要 + 第 1 轮 → 一段新摘要（用户消息与最后 1 轮保留）");
    // 压缩块占「首个被压块」的原位（旧摘要在最前 ⇒ 新摘要也在最前）。
    check(applied[0].content.find("<compressed id=1-3>") != std::string::npos,
          "新摘要覆盖 1-3 轮（旧摘要的 1-2 + 第 1 轮的 3）");
    check(applied[0].content.find("旧摘要") == std::string::npos, "旧摘要被新摘要顶掉");
    checkEq(applied[1].content, "当前问题", "用户消息原样保留");
    const std::string ctx = agent::infra::buildContextText(applied);
    check(ctx.find("comment=用户消息>当前问题") != std::string::npos, "当前需求仍在上下文里");
}

// ---- 6. 压缩素材：带 round 标签 + **不截断** ----
static void testRoundMaterial() {
    const auto msgs = taskStream();
    const std::vector<ContextBlock> blocks = selectCompressBlocks(msgs);
    const std::string material = buildRoundMaterial(msgs, blocks);
    check(material.find("<roundlist comment=历史轮次记录>") != std::string::npos, "素材带 <roundlist> 段");
    check(material.find("<round id=1>") != std::string::npos, "素材带 round 标签");
    check(material.find("a.txt") != std::string::npos, "素材含工具返回");
    check(material.find("读这两个文件") == std::string::npos, "素材不含用户消息（它不压）");
    // 🔴 2026-10-26 口径：压缩内容**不做任何截断**（截掉的素材永远进不了摘要 ⇒ 信息硬丢）。
    check(material.find("已截断") == std::string::npos, "素材不被截断（没有截断标注）");
}

// ---- 7. token 估算：消息流（含 tool_calls 参数）+ 工具定义 + system ----
static void testTokenEstimate() {
    const auto msgs = taskStream();
    const long long msg_tokens = estimateMessagesTokens(msgs);
    check(msg_tokens > 0, "消息估算 token > 0");

    // 🔴 tool_calls 的参数必须计入（真实请求里也发 ⇒ 漏算会低估好几倍）。（400 个 ASCII 字符 ≈ 100 token）。
    std::vector<Message> with_call = msgs;
    Message a;
    a.role = MessageRole::Assistant;
    a.content = "";
    ToolCall tc;
    tc.id = "c1";
    tc.name = "file_edit";
    tc.arguments_json = std::string(400, 'x');
    a.tool_calls.push_back(tc);
    with_call.push_back(a);
    const long long with_call_tokens = estimateMessagesTokens(with_call);
    check(with_call_tokens > msg_tokens, "tool_calls 参数计入估算");

    // 工具定义是每轮都带的固定开销 ⇒ 单列一项。
    std::vector<ToolDef> tools;
    ToolDef td;
    td.name = "file_read";
    td.description = std::string(200, 'd');
    td.parameters_json = std::string(400, 'p');
    tools.push_back(td);
    check(estimateToolsTokens(tools) > 0, "工具定义估算 token > 0");

    // 完整请求体 = 消息流（含 system）+ 工具定义（没有真实基线时的兜底口径）。
    Request req;
    req.system_prompt = std::string(200, 's');
    req.messages = msgs;
    req.tools = tools;
    const long long full = estimateRequestTokens(req.messages, req.tools);
    check(full > msg_tokens, "完整请求体估算 = 消息流(含 system) + 工具定义");
    // 🔴 system 已在 req.messages[0] 里 ⇒ 不能再单独加一遍（否则重复计数）。
    check(full == msg_tokens + estimateToolsTokens(tools), "完整请求体估算不重复计 system");
}

// ---- 7b. token 估算口径：按**字符**计（不是字节）----
static void testTokenEstimateByChar() {
    // 🔴 旧实现按字节 ⇒ 一个汉字算 3 token ⇒ 实测比服务商真实值偏大 3.5 倍。
    checkEq(static_cast<long long>(memoc::util::estimateTokensFromChars("你好")), 2,
            "中文按字符计（2 字 = 2 token，不是 6）");
    checkEq(static_cast<long long>(memoc::util::estimateTokensFromChars("abcd")), 1,
            "ASCII 按 4 字符 1 token");
    // 中英混排：2 个汉字(2) + 3 个 ASCII(0.75) = 2.75 ⇒ 截断为 2。
    checkEq(static_cast<long long>(memoc::util::estimateTokensFromChars("你好abc")), 2,
            "中英混排按字符计");
    // 非法字节不能崩，也不能死循环。
    check(memoc::util::estimateTokensFromChars(std::string("\x80\x80")) > 0,
          "非法 UTF-8 字节不崩");
}

// ---- 8. 用户需求 = 最后一条 user（压缩块不算）----
static void testLastUserDemand() {
    const auto msgs = taskStream();
    checkEq(lastUserDemand(msgs), "读这两个文件", "需求取最后一条 user");
    std::vector<Message> msgs2 = msgs;
    msgs2.push_back(msg(MessageRole::User, agent::infra::makeCompressedBlock(1, 2, "摘要")));
    checkEq(lastUserDemand(msgs2), "读这两个文件", "压缩块不是用户需求");
    checkEq(lastUserDemand({}), "", "没有 user 时为空");
}

// ---- 9. 阈值判定（判据 = 调用方给的「预计上下文占用」）----
static void testThresholdPlan() {
    const auto msgs = taskStream();
    Plan p = planCompression(msgs, 1000, 1000000, 0.5);
    check(!p.need_compress, "未超阈值不压");
    checkEq(static_cast<long long>(p.compress_rounds), 1, "未超阈值仍算出可压轮数（2 轮里压 1 轮，最后 1 轮留）");

    p = planCompression(msgs, 1000, 0, 0.5);
    check(!p.need_compress, "不知道模型上下文上限时不压（不编数）");

    p = planCompression({msg(MessageRole::User, "hi")}, 1000, 10, 0.5);
    check(!p.need_compress, "没有轮时不压");

    p = planCompression(msgs, 20, 20, 0.5);
    check(p.need_compress, "超阈值要压");
    checkEq(p.threshold, 10, "阈值 = context_window × ratio");
}

// ---- 9b. 预计上下文占用：真实基线 + 增量（与日志页占用率同源）----
static void testPredictedContext() {
    Request req;
    req.system_prompt = std::string(200, 's');
    req.messages = taskStream();

    // 没有真实基线 ⇒ 退回完整请求体估算。
    const long long no_base = predictedContextTokens(req, 0, 0, 0);
    check(no_base > 0, "无真实基线时用完整请求体估算");

    // 有真实基线 ⇒ 上一轮真实占用（prompt + completion）+ 本轮新增（消息估算比上一轮多多少）。
    const long long msg_now = estimateMessagesTokens(req.messages);
    const long long predicted = predictedContextTokens(req, 70000, 500, msg_now - 100);
    checkEq(predicted, 70500 + 100, "预计占用 = 上一轮真实占用(prompt+completion) + 本轮新增");

    // 消息没变 ⇒ 预计占用 = 上一轮真实值（占用率没涨就不该触发压缩）。
    checkEq(predictedContextTokens(req, 70000, 500, msg_now), 70500,
            "消息没变 ⇒ 预计占用 = 上一轮真实值");
}

// ---- 10. 随包发布的 compress.yaml 能被正确解析（配置真源不许解析失败） ----
static void testCompressYaml() {
    #ifndef MEMOC_ROOT_DIR
    #define MEMOC_ROOT_DIR "."
    #endif
            const std::string path = std::string(MEMOC_ROOT_DIR) + "/src/.memoc/agent/compress.yaml";
            InternalDef def;
            std::string err;
            const bool ok = loadInternalDef(path, &def, &err);
            check(ok, "compress.yaml 解析成功（" + path + "）");
            if (ok) {
                checkEq(def.name, "compress", "yaml 机制名");
                check(!def.system.empty(), "yaml system 模板非空");
                check(!def.prompt.empty(), "yaml user 模板非空");
                check(def.prompt.find("{user_demand}") != std::string::npos, "user 模板含 {user_demand}");
                check(def.prompt.find("{tool_results}") != std::string::npos, "user 模板含 {tool_results}");
                // 🔴 块标量（|-）的正文是**字面量**：行首 '#' 不是注释（YAML 规范）。
                //    老实现把它当注释吃掉 ⇒ prompt 模板的 markdown 小标题被吞 ⇒
                //    发给 LLM 的 user 消息丢了结构。
                check(def.prompt.find("## 用户当前需求") != std::string::npos,
                      "user 模板保留 markdown 小标题（块标量里的 # 不是注释）");
                check(def.prompt.find("## 待压缩的历史上下文") != std::string::npos,
                      "user 模板保留第二段小标题");
                // 🔴 轮分块是**上下文文本**的结构，不是压缩提示词的事 ⇒ system 模板里不许再讲它。
                check(def.system.find("<round id=") == std::string::npos,
                      "system 模板不再描述 round 分块（那是上下文文本的结构）");
                // 🔴 2026-10-26 口径：摘要长度要求**写死在 system 段**（30%-50%），
                //    不由代码计算、不用占位符替换。
                check(def.system.find("30%-50%") != std::string::npos,
                      "system 模板写死 30%-50% 的长度要求");
                check(def.system.find("{") == std::string::npos,
                      "system 模板不含任何占位符（长度要求写死）");
                auto param = [&def](const char* k) {
                    auto it = def.params.find(k);
                    return it == def.params.end() ? std::string() : it->second;
                };
                // 🔴 数值策略（开关 / 触发比例）真源 = base_config 的 compress 段，不在 yaml 里。
                check(param("threshold_ratio").empty(), "yaml 里没有 threshold_ratio（已移到 base_config）");
                check(param("max_input_bytes").empty(), "yaml 里没有 max_input_bytes（不做截断）");
                check(param("max_chars").empty(), "yaml 里没有 max_chars（长度写死在 prompt）");
                check(param("enabled").empty(), "yaml 里没有 enabled（已移到 base_config）");
                check(!param("summary_marker").empty(), "yaml summary_marker 非空");
            }
}

// ---- 11. 变量渲染 ----
static void testTemplateRender() {
    const std::map<std::string, std::string> vars = {{"a", "AAA"}, {"b", "BBB"}};
    checkEq(renderTemplate("x={a} y={b}", vars), "x=AAA y=BBB", "变量替换");
    checkEq(renderTemplate("x={missing}", vars), "x=", "缺变量替换成空串");
    checkEq(renderTemplate("无占位", vars), "无占位", "无占位原样返回");
}

// ---- 12. uipc 协议帧：compress 事件（界面「正在压缩上下文..」靠它） ----
static void testUipcCompressFrame() {
    const std::string frame = agent::uipc::encodeCompress("sid-1", "start", "正在压缩上下文");
    check(frame.find("\"t\":\"compress\"") != std::string::npos, "协议帧 t=compress");
    check(frame.find("\"sid\":\"sid-1\"") != std::string::npos, "协议帧带 sid");
    check(frame.find("\"state\":\"start\"") != std::string::npos, "协议帧带 state=start");
    check(frame.find("\"label\":\"正在压缩上下文\"") != std::string::npos, "协议帧带 label");
    check(!frame.empty() && frame.back() == '\n', "协议帧以换行结尾（行协议）");
    const std::string end_frame = agent::uipc::encodeCompress("sid-1", "end", "");
    check(end_frame.find("\"state\":\"end\"") != std::string::npos, "协议帧 state=end");
}

}  // namespace

int main() {
    std::cout << "=== compress_policy 选材与阈值 ===" << std::endl;
    testBlockSplitting();
    testContextText();
    testCompressedBlock();
    testSelectBlocks();
    testSelectBlocksWithOldSummary();
    testRoundSummaryApply();
    testCompressedTailNotAssistant();
    testRoundSummaryReplacesOld();
    testRoundMaterial();
    testTokenEstimate();
    testTokenEstimateByChar();
    testLastUserDemand();
    testThresholdPlan();
    testPredictedContext();
    testCompressYaml();
    testTemplateRender();
    testUipcCompressFrame();
    std::cout << "=== compress_policy: PASS " << g_pass << " / FAIL " << g_fail << " ===" << std::endl;
    return g_fail == 0 ? 0 : 1;
}