// section_util.h —— midware 端 section 协议块的**注入侧**模板(自动标题指令)
// 协议块**解析**统一在 src/utils/support/section_text.h(XML / JSON 两种形态 + 围栏容错),
// midware / storage / agent 共用同一份实现,本文件只留「怎么教模型输出」这一半。
#pragma once
#include <string>

namespace midware {

// 自动标题指令模板(按 model_name 切 XML / JSON 形态)—— 注入侧唯一真源。
std::string setTitlePromptFor(const std::string& model_name);

}  // namespace midware
