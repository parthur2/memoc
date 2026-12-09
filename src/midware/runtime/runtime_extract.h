// runtime_extract.h —— 归档解压与静默安装（安装落盘的最后一段）
#pragma once

#include <string>

namespace midware::runtime {

/// 解压归档到目标目录（zip / tar.*）；成功后剥掉顶层单目录。失败写 err。
bool extractArchive(const std::string& archive, const std::string& destDir, std::string* err);

/// 剥掉目标目录下的顶层单目录（官方包普遍带一层 node-vX-win-x64/）。没有顶层目录时原样返回。
bool stripTopDir(const std::string& destDir, std::string* err);

/// 跑 exe 静默安装：argsTpl 里的 {dir} 替换成 targetDir。失败写 err。
bool runSilentInstaller(const std::string& exePath, const std::string& argsTpl,
                         const std::string& targetDir, std::string* err);

}  // namespace midware::runtime
