// upload_internal.h —— upload 模块内部跨 TU 的声明（不对外暴露）。
#pragma once

#include "upload_files.h"

#include <cstddef>
#include <string>

namespace midware {
namespace upload {

// 找下一个 <filelist> 标签；成功写标签区间 [*begin,*end) 与解析出的属性。
bool nextFileListTag(const std::string& t, size_t from, size_t* begin, size_t* end,
                     FileRef* ref);

// 字节串里有没有 NUL / 控制字符（判「是不是二进制」）。
bool looksBinary(const std::string& data);

}  // namespace upload
}  // namespace midware
