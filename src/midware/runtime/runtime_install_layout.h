// runtime_install_layout.h —— 安装落地口径：把解压结果整形成「运行时根目录」的形状
#pragma once

#include <string>

namespace midware::runtime {

/// 按 catalog 的 install_layout 整形已解压的目录（就地修改 tmpDir）。
/// flat    = 保持现状（解压时已剥掉顶层单目录）；
/// merge   = 把 tmpDir 下所有组件目录递归合并到根（Rust 的 rustc/ + cargo/ + rust-std/ 多组件包）；
/// promote = 把 install_subpath 指定的子目录提升为根（Qt 的 <版本>/<kit> 两层布局）。
/// 失败写 err。
bool applyInstallLayout(const std::string& layout, const std::string& subpath,
                        const std::string& tmpDir, const std::string& version, std::string* err);

}  // namespace midware::runtime
