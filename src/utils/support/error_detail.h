// utils/support/error_detail.h —— **错误明细**的统一编解码（用户 2026-11-01 要求）。
// 凡是报错级的错误都往 messagelist / subagentlist 的 errordata 列存一份：错误原因 + 错误所属模块
// + 出错时的定位 ID。编码形态 = JSON 原文；解码取不到 ⇒ 当「没有错误明细」（不编数、不编模块）。
#pragma once

#include <string>
#include <string_view>

namespace memoc::util::errdetail {

// 一条错误明细。
struct ErrorDetail {
    std::string reason;    // 错误原因（人类可读）
    std::string module;    // 错误所属模块（如 "subagent.spawn" / "session_status_watch"）
    long long   project_id = 0;
    std::string conversation_id;
    long long   msg_id = 0;
    long long   subid = 0;
    long long   round_id = 0;   // 出错的轮号（0 = 不适用）
    long long   at_ms = 0;      // 记录时刻（毫秒时间戳；0 = 不写）
};

// 编码成 JSON 原文（errordata 列的值）。
// 参数：d = 错误明细。返回：JSON 字符串（reason 为空 ⇒ 返回空串 = 不写）。
std::string encode(const ErrorDetail& d);

// 解码 errordata 列的值。参数：raw = 列值；out = 出参。
// 返回：解出了至少一个字段 ⇒ true；空串 / 非法 JSON ⇒ false（out 不变）。
bool decode(std::string_view raw, ErrorDetail* out);

// 人类可读的一行摘要（列表/提示用；解码不出来 ⇒ 回落原文首行）。
std::string summary(std::string_view raw);

}  // namespace memoc::util::errdetail
