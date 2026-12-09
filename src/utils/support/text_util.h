// utils/support/text_util.h —— 字符串与编码：UTF-8/UTF-16 互转、安全截断、裁剪、大小写、时间戳、token 估算。
// 全部无状态纯函数，不依赖任何业务类型，可被 storage / midware / agent 任一层直接引用。
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace memoc::util {

// UTF-8 → UTF-16。仅 Windows 有意义，非 Windows 返回空串。
// 用在需要窄串构造 std::filesystem::path 之前：Windows 会按 ANSI 代码页解释窄串，中文会抛异常。
std::wstring utf8ToWide(const std::string& s);

// UTF-16 → UTF-8。仅 Windows 有意义，非 Windows 返回空串。
std::string wideToUtf8(const std::wstring& w);

// 字节串是否合法 UTF-8（拒绝过长编码 / 代理区 / 越界码点）。
bool isValidUtf8(std::string_view s);

// 任意字节串 → 合法 UTF-8。已合法则原样返回；否则按系统代码页解码（Windows），
// 仍不合法则逐字节替换成 U+FFFD。
// 子进程输出 / 二进制文件内容落库前必须走这里：非 UTF-8 字节进 SQLite 的 TEXT 列后，
// 整行会按 UTF-8 解码失败 → 那一行谁也读不出来。
std::string bytesToUtf8(std::string_view raw);

// 按 UTF-8 字符边界截断到不超过 maxBytes 字节；不会切出半个多字节字符。
// maxBytes 小于首字符长度时返回空串。
std::string utf8Truncate(const std::string& s, std::size_t maxBytes);

// 取**末尾**不超过 maxBytes 字节的子串；切点落在 UTF-8 字符边界上（不切半个多字节字符）。
// 用途：工具结果截断时「头尾各留一半」的尾段。
std::string utf8Tail(const std::string& s, std::size_t maxBytes);

// 取 [offset, offset+length) 的子串（**字节**偏移）：两端切点自动落到 UTF-8 字符边界上。
// 用途：按字节偏移分段读文件 / 翻页读缓存（两端都不切半个多字节字符）。
std::string utf8Slice(const std::string& s, std::size_t offset, std::size_t length);

// 按「整行」取一段：窗口末端所在的那一行**读完整**（不切半行）。
// 若补齐整行会超出「上限 + 容差」⇒ 退回按字节硬截断（切点落在 UTF-8 字符边界上）。
// 用途：工具结果分段读（file_read / grep_read）—— 半个汉字进 prompt 是乱码，半行也读不出意思。
struct LineSlice {
    std::string text;         // 取到的内容
    std::size_t start = 0;    // 实际起点（= 请求的 offset）
    std::size_t end = 0;      // 实际终点（字节数，含在 text 里）
    std::size_t next = 0;     // 下一段的**真实**起点（硬截断时 = 截断位置）
    bool whole_line = false;  // true = 整行读完；false = 字节硬截断
};
// 参数：s = 全文；offset = 起始字节偏移；limit = 本次上限（字节）；tolBytes = 补齐整行的容差。
LineSlice sliceByLines(const std::string& s, std::size_t offset, std::size_t limit,
                       std::size_t tolBytes);

// 带 BOM 的 UTF-16 字节串（FF FE = LE / FE FF = BE）→ UTF-8 文本；不是 UTF-16 ⇒ 原样返回。
// 用途：Windows 上用 UTF-16 保存的源码/文档，按字节分段读之前先统一成 UTF-8，
// 否则按字节切会把一个汉字劈成两半（半个字符进 prompt，模型看到乱码）。
std::string utf16BomToUtf8(std::string_view raw);

// 去掉首尾空白（space/tab/newline 等 std::isspace 认可字符），返回新串。
std::string trim(std::string s);

// UTF-8 字符（码点）数；非法字节按 1 个字符算（不崩溃、不漏计）。
std::size_t utf8CharCount(std::string_view s);

// 非空白字符数（去掉 space/tab/CR/LF/VT/FF）—— 中文任务的「字数」口径。
// 用途：写文件的工具回执只给字节数时，中文任务要的是「字数」，
// 模型只能自己起 shell 去数 ⇒ 会反复重写同一份文件直到数对（实测 9 次 file_write）。
std::size_t utf8NonSpaceCharCount(std::string_view s);

// s 是否以 prefix 开头；prefix 为空恒为 true。
bool startsWith(const std::string& s, const std::string& prefix);

// ASCII 小写转换，返回新串；非 ASCII 字节原样保留。
std::string toLower(std::string s);

// 本地时间，格式 YYYY-MM-DDTHH:MM:SS（不含时区后缀）。
std::string nowIso8601();

// 粗略估算 token 数：CJK/多字节**字符** ≈ 1 token/字符，ASCII ≈ 1 token/4 字符。
// 用于流式 tps、日志表头的占用量、roundlist.usage 的估算字段、上下文压缩的兜底估算。
// 🔴 必须按**字符**计（不是字节）：旧实现按字节 ⇒ 一个汉字算 3 token，
//    实测比服务商真实值偏大 3.5 倍（真实 72.1k ⇒ 估成 252.6k）⇒ 压缩判据与日志占用率对不上。
double estimateTokensFromChars(const std::string& s);

// 流式字节转 UTF-8：pending 是上一轮残留的原始字节（跨块被切断的多字节字符）。
// 返回本轮可安全使用的 UTF-8 文本；pending 被更新为新的残留字节。
// 子进程输出（cmd.exe 用 OEM 代码页）必须走这里：逐块单独转换会把跨块边界
// 的多字节字符切坏 —— 落盘是乱码，进 SQLite TEXT 列后整行都读不出来。
std::string bytesToUtf8Stream(std::string* pending, const std::string& chunk);

// 行级差异统计（before → after 的增删行数）。
struct LineDiff {
    int added = 0;      // 新增行数
    int removed = 0;    // 删除行数
};

// 两段文本的行级增删（LCS 对齐）。文本过大时退化为净行数（不 OOM、不编造）。
// 文件改动的 +/- 行数用它算：整文件替换 = 删旧增新，单点编辑 = 只算改动的行。
LineDiff diffLines(std::string_view before, std::string_view after);

// 逐行差异的一行操作。
//   kind     ' ' 上下文（两侧都有）/ '-' 只在旧侧（被删）/ '+' 只在新侧（新增）
//   old_line 旧文件行号（1-based；0 = 旧侧不存在这一行）
//   new_line 新文件行号（1-based；0 = 新侧不存在这一行）
//   text     行文本（不含行尾换行）
struct LineOp {
    char        kind = ' ';
    int         old_line = 0;
    int         new_line = 0;
    std::string text;
};

// 一组连续的差异块（带上下文行），对应 unified diff 的一个 hunk。
struct LineHunk {
    int              old_start = 0;   // 块内首行的旧行号（1-based；0 = 纯新增块）
    int              new_start = 0;   // 块内首行的新行号（1-based；0 = 纯删除块）
    std::vector<LineOp> lines;
};

// 逐行差异操作序列（LCS 回溯）。与 diffLines 同一套对齐口径，但**给出逐行内容**。
// 文本过大（行数乘积超上限）时返回空数组 —— 调用方据此退回「只报增删行数」，不编造逐行块。
std::vector<LineOp> diffLineOps(std::string_view before, std::string_view after);

// 把逐行操作序列分组成 hunk（context = 上下文行数；0 = 只留改动行本身）。
// 相隔超过 2*context 行的两处改动会被拆成两个 hunk（与 unified diff 同口径）。
std::vector<LineHunk> groupLineHunks(const std::vector<LineOp>& ops, int context = 3);

}  // namespace memoc::util
