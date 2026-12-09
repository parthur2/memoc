// section_util.cpp —— midware 端 section 协议块的注入侧模板(自动标题指令)
// 协议形态判定复用 agent/infra/llm/tool_protocol.h(模型名 → 协议的唯一真源),
// 这里不再另抄一份模型名单(旧实现抄了一份,minimax 名单要改两处,已收敛)。
#include "section_util.h"

#include "../../agent/infra/llm/tool_protocol.h"

namespace midware {

std::string setTitlePromptFor(const std::string& model_name) {
    // 措辞必须是「附加要求」而不是「任务」:旧措辞把生成标题说成唯一任务,
    // 模型直接去生成标题 —— 用户这一轮的问题没人答(桌面端每轮都被劫持的根因)。
    const std::string head = "先完整回答用户的问题;回答完成后,再另起一行输出本次会话的标题"
                             "(100字以内,不得带标点符号).";
    if (agent::infra::llm::toolCallProtocolFor(model_name) ==
        agent::infra::llm::ToolCallProtocol::JsonCompat) {
        return head + "输出一行 JSON,例子:{\"section\":\"settitle\",\"title\":\"标题内容\"}";
    }
    return head + "输出一行区块,例子:<section tp=settitle title=标题内容></section>";
}

}  // namespace midware
