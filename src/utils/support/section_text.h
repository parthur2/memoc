// utils/support/section_text.h —— `<section tp=*>` 协议块解析（XML / JSON + 围栏容错）
// 纯函数、零外部依赖：storage / midware / agent 任一层都能引用；两种形态统一渲染成
// XML(Block::raw)让消费方只认一种；模型爱把 JSON 块包在 ```json 里，解析照样认。
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace memoc::util::section {

// 协议块内一个 step 元素
struct Step {
    int         index = 0;        // index 属性(缺失/非数字=0)
    std::string title;
    std::string description;
    std::string status;           // 原文(消费方按需归一)
};

// 一个协议块（XML / JSON 归一后的同一形态）
struct Block {
    std::string tp;                                     // tp 属性(空=无效块)
    std::vector<std::pair<std::string, std::string>> attrs;  // 开标签全部属性
    std::vector<Step> steps;
    std::string raw;                                    // 归一后的 XML 原文
};

// 全部已闭合协议块（XML + JSON；未闭合的尾部不算）。
std::vector<Block> parseAll(std::string_view text);

// 首个 tp=tasksteps 块；没有 → 默认构造的 Block(tp 为空)。
Block parseTaskSteps(std::string_view text);

// 剥掉全部协议块，只留正文。
// 协议块被 ```json 围栏包住时，围栏标记一起剥（围栏内其余正文保留）。
std::string stripAll(std::string_view text);

// 全部协议块的归一 XML 原文（每块一行）——落 roundlist.section 用。
std::string extractAll(std::string_view text);

// settitle 块里的标题（XML / JSON 两种形态）；没有 → 空串。
std::string parseTitle(std::string_view text);

}  // namespace memoc::util::section
