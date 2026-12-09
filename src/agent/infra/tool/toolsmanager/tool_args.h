// tool/toolsmanager/tool_args.h —— 工具参数归一（入口统一处理；由工具自己的 JSON Schema 驱动）。
#pragma once

#include <string>

#include "../../../../utils/support/json_mini.h"

namespace agent::infra::tool_args {

/// 按工具的参数 schema 归一：声明为 integer/number 的属性，值写成字符串的一律转成数字
/// （模型常把整数写成字符串；不归一 ⇒ 参数被静默丢弃，如 grep 的 max_matches）。
/// 参数：tool_name = 工具名（报错时说清是谁）；schema_json = 该工具的参数 schema；
///       args = 模型给的参数（就地改写）。返回：空串 = 归一后可用；非空 = 错误原因。
std::string normalizeNumericArgs(const std::string& tool_name, const std::string& schema_json,
                                  json_mini::Value* args);

/// 按工具的参数 schema 归一：声明为 boolean 的属性，值写成字符串的一律转成布尔
/// （模型常把布尔写成字符串；不归一 ⇒ 参数被静默忽略、按默认值执行，如 file_edit 的 replace_all）。
/// 认不出的值**直接拒这次调用**（[bad_param]），绝不静默当默认值。
/// 参数：与 normalizeNumericArgs 同口径。返回：空串 = 归一后可用；非空 = 错误原因。
std::string normalizeBooleanArgs(const std::string& tool_name, const std::string& schema_json,
                                 json_mini::Value* args);

}  // namespace agent::infra::tool_args
