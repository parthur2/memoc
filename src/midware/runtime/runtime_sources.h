// runtime_sources.h —— 版本源选择：界面语言只决定「先用哪个源」，优先级表写在 catalog 里
#pragma once

#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 候选源排序：catalog 的 source_priority（界面语言 → 源 id 顺序）里排前面的在前；
/// 没列到的源按 catalog 声明顺序垫后。语言级原址源（versions_url）的源 id 固定是 origin。
std::vector<EffSource> orderedSources(const LangDef& def, const std::vector<std::string>& priority);

/// 逐源取版本并合并去重（版本号去重，先到者优先保留资产地址）；取够 limit 条就停。
/// 全部源都没取到时回原因码（http_error / github_rate_limit / parse_failed / no_source）。
SourceFetch fetchMerged(const LangDef& def, const std::vector<std::string>& priority);

}  // namespace midware::runtime
