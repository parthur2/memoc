//! 检索引擎的纯算法支撑件：目录遍历 / glob / 二进制扩展名表 / 编码与二进制探测。
//! 这些函数不依赖 memoc 的任何设施，全部从 memochat 的 builtin.grep.search 平移过来。

pub mod detect;
pub mod fsutil;
pub mod policy;
