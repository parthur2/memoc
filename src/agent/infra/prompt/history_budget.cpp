// prompt/history_budget.cpp —— 历史文本压缩实现（唯一口径）
#include "infra/prompt/history_budget.h"

#include <algorithm>
#include <string>
#include <vector>

namespace agent {
namespace history {

namespace {

// 为什么必须压：output 是原样进 prompt 的 —— file_read 会把整个文件贴回来，shell 失败会把
// 整条 Traceback 贴回来；参数解析畸形时整个正文会落进 params。实测同一任务第 3 轮 prompt 里
// 12.8K 字符有一半是"早就不需要、但每轮都要重读"的旧输出。上下文越脏，模型越容易抓错重点。
// 取舍：留**头 + 尾**（错误摘要常在尾部，文件结构与开头常在头部），中间省略并标注省略量，
// 让模型自己判断要不要 file_read 重看 —— 而不是让它在垃圾里找。
// 但「盲截头尾」会吃掉唯一可执行的那行诊断（实测 2026-10-18）：7KB 的 unittest 输出里
// `File "...ledger/store.py", line 19, in _load` + `json.load(f)` 正好落在中段，被省略后
// 模型只能看到尾部 `JSONDecodeError` + `FAILED (errors=4)` —— 它据此猜"读的是默认
// accounts.json"，连续 6 轮重写 tests/test_store.py，errors 一个没少；同一任务不压缩时
// 每轮都能看到该行，一次 file_edit 就修对。所以：省略中段时要把**诊断行**单独捞出来接在后面。

constexpr std::size_t kDiagMaxLines = 12;
constexpr std::size_t kDiagMaxChars = 720;

// 只认「能指向失败位置或失败类型」的行，避免又把噪音捞回来。
bool looksDiagnostic(const std::string& line) {
    return line.find("\", line ") != std::string::npos
        || line.find("Traceback (most recent call last)") != std::string::npos
        || line.find("FAILED") != std::string::npos
        || line.find("Ran ") != std::string::npos
        || line.find("ERROR:") != std::string::npos
        || line.find("Error:") != std::string::npos
        || line.find("Exception:") != std::string::npos
        || line.find("error:") != std::string::npos
        || line.find("error[") != std::string::npos
        || line.find("--> ") != std::string::npos;
}

// 解释器/标准库的栈帧不入选：模型改不了它们，而它们正是把预算吃光的东西
// （实测一条 unittest 报错的 6 个栈帧里有 3 个是 json/__init__.py）。
bool isStdlibFrame(const std::string& line) {
    return line.find("\\Lib\\") != std::string::npos
        || line.find("/lib/python") != std::string::npos
        || line.find("site-packages") != std::string::npos;
}

std::vector<std::string> pickDiagnosticLines(const std::string& body) {
    std::vector<std::string> out;
    std::size_t used = 0;
    std::size_t pos = 0;
    while (pos < body.size() && out.size() < kDiagMaxLines) {
        const std::size_t nl = body.find('\n', pos);
        std::string line = body.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? body.size() : nl + 1;
        if (!looksDiagnostic(line) || isStdlibFrame(line)) continue;
        if (line.size() > 160) line.resize(160);
        if (std::find(out.begin(), out.end(), line) != out.end()) continue;
        if (used + line.size() + 1 > kDiagMaxChars) break;
        used += line.size() + 1;
        out.push_back(line);
    }
    return out;
}

} // namespace

std::string boundedText(const std::string& s, std::size_t maxLen,
                        std::size_t headLen, std::size_t tailLen) {
    if (s.size() <= maxLen) return s;
    auto floorBoundary = [&](std::size_t pos) {
        while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) --pos;
        return pos;
    };
    const std::size_t head = floorBoundary(std::min(headLen, s.size()));
    const std::size_t tail = floorBoundary(s.size() - std::min(tailLen, s.size() - head));
    if (tail <= head) return s.substr(0, head) + "…（已省略 " + std::to_string(s.size() - head) + " 字符）";

    const std::string middle = s.substr(head, tail - head);
    std::vector<std::string> diags = pickDiagnosticLines(middle);
    std::string diagBlock;
    if (!diags.empty()) {
        diagBlock = "（上面省略段里的关键诊断行）\n";
        for (const auto& d : diags) diagBlock += d + "\n";
    }
    return s.substr(0, head) + "\n…（已省略 " + std::to_string(tail - head) + " 字符）…\n"
         + diagBlock + s.substr(tail);
}

std::string boundedOutput(const std::string& s) {
    return boundedText(s, 800, 550, 200);
}

std::string boundedParam(const std::string& s) {
    return boundedText(s, 200, 160, 0);
}

} // namespace history
}  // namespace agent
