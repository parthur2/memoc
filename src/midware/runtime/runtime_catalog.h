// runtime_catalog.h —— 语言目录（catalog yaml 的读取与查询；数据驱动，不写死语言规则）
#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 语言目录：来自 <exeDir>/.memoc/runtime_catalog.yaml。
class Catalog {
public:
    static Catalog& instance();

    /// 读取 catalog（幂等）；err 非空表示读失败（目录里没有 catalog 时返回空目录，不报错）。
    bool load(const std::string& exeDir, std::string* err);

    /// 强制重新读取 catalog（换目录时用；load 幂等所以换目录必须走这里）。
    bool reload(const std::string& exeDir, std::string* err);

    bool loaded() const;

    /// 全部语言定义（按 order 排序）。
    const std::vector<LangDef>& langs() const;
    /// 按 id 查语言；找不到返回 nullptr。
    const LangDef* find(const std::string& id) const;

    /// 界面语言 → 版本源优先顺序（catalog 的 source_priority 段；没配 ⇒ 空表）。
    const std::vector<std::string>& sourcePriority(const std::string& uiLang) const;

private:
    bool parse(const std::string& text, std::string* err);
    /// 解析期间独占（后台线程也可能调 load：解析只允许一个线程做）。
    std::mutex mu_;
    /// 读侧靠它看发布顺序：load 写完 langs_ 才置 true（release / acquire 配对）。
    std::atomic<bool> loaded_{false};
    std::vector<LangDef> langs_;
    /// 语言 → 源 id 顺序（source_priority 段；数据驱动，代码不写死语言规则）。
    std::map<std::string, std::vector<std::string>> sourcePriority_;
};

}  // namespace midware::runtime
