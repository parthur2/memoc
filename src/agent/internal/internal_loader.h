// internal/internal_loader.h —— 内部机制 yaml 的加载与变量渲染
#pragma once

#include <map>
#include <string>

#include "internal/internal_def.h"

namespace agent::internal {

// 从 yaml 加载内部机制定义。
// path: yaml 路径；out: 解析结果；err: 失败原因（可空）。
// 约定键：name / system / prompt / temperature；
//        其余标量键收进 def.params（机制自己按 key 取，不在通用层写死语义）。
bool loadInternalDef(const std::string& path, InternalDef* out, std::string* err);

// 模板变量替换：把 tpl 里的 "{key}" 换成 vars[key]（缺省替换成空串）。
std::string renderTemplate(const std::string& tpl,
                           const std::map<std::string, std::string>& vars);

}  // namespace agent::internal
