// model/entity/round.h —— 轮次行结构（RoundRow）
// 对应 project.db.roundlist 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct RoundRow {
    long long   round_id = 0;       // roundlist.round_id（项目内全局自增 PK，**不参与寻址**）
    long long   conv_round = 0;     // 有效轮号：round_no>0 取 round_no，否则取会话内行序
    long long   project_id = 0;
    long long   conv_id = 0;        // 所属会话（= conversationlist.conv_id）
    long long   subid = 0;
    long long   msg_id = 0;         // 所属消息（= messagelist.msg_id；0 = 本轮无消息）
    long long   round_no = 0;       // 会话累计轮号（业务键分量；老行为 0）
    long long   rtype = 0;          // 行类型：0 = 普通轮；1 = 压缩标签行（业务键分量）
    std::string model_id;
    std::string systemmsg;
    std::string usermsg;       // 本轮送进模型的完整输入上下文(不含 system)
    std::string insert_msg;    // 用户「插入」的补充信息原文(并入本轮上下文);空串=本轮无插入
    std::string compressed_ctx;// 压缩后实际发给模型的上下文(没压 = 空串)
    std::string error;          // 本轮错误信息(LLM 调用失败 / 连续无完成信号等;空串 = 本轮正常)
    std::string think;
    std::string content;
    std::string toolcalls;        // 整轮工具调用(JSON 数组)
    std::string section;          // 整轮 section 协议块(归一 XML)
    std::string usage;            // 整轮 token 用量明细(JSON：模型限制/本轮实际/工具占用/缓存)
    long long   createtime = 0;
    long long   lastupdate = 0;
    long long   usage_tokens = 0;
    double      performtk = 0.0;

    static RoundRow fromRawRow(const db::RawRow& r);
    static std::vector<RoundRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

// 一条**压缩标签行**（rtype=1）的写入载荷：内部机制压缩一次 = 一行。
// 🔴 与普通轮同 convId/subid/round_no，靠 rtype 区分 ⇒ 写入必须走独立的 rtype=1 通道，
//    绝不能复用普通轮的 ensure/append*（那些语句都带 rtype=0）。
struct CompressRoundSpec {
    std::string model_id;       // 内部压缩用的模型
    std::string systemmsg;      // 发给内部 LLM 的 system 全文（模板渲染后）
    std::string usermsg;        // 发给内部 LLM 的 user 全文（模板渲染后，含被压素材原文）
    std::string think;          // 内部 LLM 的思考
    std::string content;        // 内部 LLM 返回的摘要原文
    std::string usage_json;     // 内部调用的 token 用量明细 + compress 统计段(JSON)
    long long   usage_tokens = 0;
    double      performtk = 0.0;
};

}  // namespace agent::storage::model::entity