// support/yaml_mini.h —— 轻量 YAML 子集解析器（手写，零外部依赖）
#pragma once
#include <string>
#include <vector>
#include <map>
#include <cctype>
#include <cstdlib>
#include <cerrno>

namespace agent {

struct YamlValue {
    enum Type { Null, Str, Num, Bool, Arr, Map };
    Type type = Null;
    std::string str;          // Str 时有效
    double num = 0;           // Num 时有效
    bool b = false;           // Bool 时有效
    std::vector<YamlValue> arr;
    std::map<std::string, YamlValue> map;

    bool isNull()  const { return type == Null; }
    bool isString()const { return type == Str; }
    bool isNumber()const { return type == Num; }
    bool isBool()  const { return type == Bool; }
    bool isArray() const { return type == Arr; }
    bool isMap()   const { return type == Map; }

    const YamlValue* get(const std::string& k) const {
        if (type != Map) return nullptr;
        auto it = map.find(k);
        return it == map.end() ? nullptr : &it->second;
    }
    // 取字符串（数字/布尔也转字符串；缺省返回 def）
    std::string strOr(const std::string& def) const {
        if (type == Str) return str;
        if (type == Num) return std::to_string((long long)num);
        if (type == Bool) return b ? "true" : "false";
        return def;
    }
    int intOr(int def) const {
        if (type == Num) return (int)num;
        if (type == Str) { char* e; errno = 0; long v = strtol(str.c_str(), &e, 10); if (e != str.c_str() && errno == 0) return (int)v; }
        return def;
    }
    bool boolOr(bool def) const {
        if (type == Bool) return b;
        if (type == Num) return num != 0;
        if (type == Str) { std::string s = str; for (auto& c : s) c = (char)tolower(c); if (s == "true" || s == "yes" || s == "on") return true; if (s == "false" || s == "no" || s == "off") return false; }
        return def;
    }
};

namespace yaml_mini_detail {

struct Line { std::string content; int indent = 0; int lineno = 0; };

// 去除行尾 \r，计算前导空格缩进
static std::vector<Line> splitLines(const std::string& text) {
    std::vector<Line> out;
    std::string cur;
    int lineno = 0;
    for (size_t i = 0; i <= text.size(); i++) {
        char c = (i < text.size()) ? text[i] : '\n';
        if (c == '\n') {
            lineno++;
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            out.push_back({cur, 0, lineno});
            cur.clear();
        } else cur += c;
    }
    for (auto& ln : out) {
        size_t n = 0;
        while (n < ln.content.size() && ln.content[n] == ' ') n++;
        ln.indent = (int)n;
        ln.content = ln.content.substr(n);
    }
    return out;
}

// 去掉行内注释：遇到前面是空白或行首的 # 截断
static void stripComment(std::string& s) {
    bool inS = false, inD = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (inS) { if (c == '\'') inS = false; continue; }
        if (inD) { if (c == '"') inD = false; continue; }
        if (c == '\'') { inS = true; continue; }
        if (c == '"') { inD = true; continue; }
        if (c == '#') {
            if (i == 0 || s[i-1] == ' ' || s[i-1] == '\t' || s[i-1] == ':') {
                while (s.size() > i && s.back() == ' ') s.pop_back();
                s.resize(i);
                while (!s.empty() && s.back() == ' ') s.pop_back();
                return;
            }
        }
    }
}

static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b-1])) b--;
    return s.substr(a, b - a);
}

// 解析标量（去掉引号/注释）→ YamlValue
static YamlValue scalar(const std::string& raw) {
    std::string s = trim(raw);
    stripComment(s);
    s = trim(s);
    if (s.empty()) return YamlValue{};
    if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') {
        YamlValue v; v.type = YamlValue::Str; v.str = s.substr(1, s.size() - 2);
        return v;
    }
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        YamlValue v; v.type = YamlValue::Str; std::string r;
        for (size_t i = 1; i + 1 < s.size(); i++) {
            if (s[i] == '\\' && i + 2 < s.size()) {
                char n = s[i+1];
                if (n == 'n') { r += '\n'; i++; }
                else if (n == 't') { r += '\t'; i++; }
                else if (n == 'r') { r += '\r'; i++; }
                else if (n == '\\') { r += '\\'; i++; }
                else if (n == '"') { r += '"'; i++; }
                else r += s[i];
            } else r += s[i];
        }
        v.str = r;
        return v;
    }
    if (s == "null" || s == "~" || s == "Null" || s == "NULL") return YamlValue{};
    if (s == "true" || s == "True" || s == "TRUE") { YamlValue v; v.type = YamlValue::Bool; v.b = true; return v; }
    if (s == "false" || s == "False" || s == "FALSE") { YamlValue v; v.type = YamlValue::Bool; v.b = false; return v; }
    {
        errno = 0;
        char* e = nullptr;
        double d = strtod(s.c_str(), &e);
        bool isNum = (e != s.c_str() && e != nullptr && *e == '\0' && errno == 0);
        if (isNum) { YamlValue v; v.type = YamlValue::Num; v.num = d; return v; }
    }
    YamlValue v; v.type = YamlValue::Str; v.str = s;
    return v;
}

// 解析诊断：缩进错位这类「不报错但结果不对」的问题必须**能被看见**。
// 🔴 为什么要留诊断通道：本仓 yaml_mini 历史上有个致命坑 —— 列表项缩进一旦错位
//    （比同级少/多），解析会**静默吞掉后续整个文档**（后面所有顶层键都没了），
//    而调用方拿到的只是一个「少几个工具」的结果 ⇒ 模型那边表现为「工具凭空不见了」，
//    排查成本极高。⇒ 解析器必须把「哪里不对」交出去。
struct Diag {
    std::string message;   // 人话描述（不含文件/行号，调用方补上下文）
    int lineno = 0;        // 出错的行号（1-based；0 = 未知）
    bool fatal = false;    // true = 这份 yaml 不可信（已按最保守方式解析）
};

// 前向声明：parseChildArray / parseChildMap 与 parseMap 互相递归。
static YamlValue parseMap(const std::vector<Line>& lines, int& idx, int parentIndent, Diag* diag);

// 六个合法的块标量标记（`|` 字面 / `>` 折叠，各带 - 剥尾 / + 保留 / 无 三种 chomping）。
// 三者差异不解析，也不支持显式缩进指示符（如 `|2`），统一按保留内部换行处理。
static bool isBlockMarker(const std::string& val) {
    return val == "|"  || val == ">"  || val == "|-" || val == ">-"
        || val == "|+" || val == ">+";
}

// `>` 折叠：单个换行 → 空格；连续空行 → 保留一个换行。
static std::string foldBlockLines(const std::string& block) {
    std::string f;
    bool prevNL = false;
    for (char ch : block) {
        if (ch == '\n') {
            if (prevNL) f += '\n';
            else f += ' ';
            prevNL = true;
        } else { f += ch; prevNL = false; }
    }
    return f;
}

// 该行是否算 yaml 结构行：空行/注释/列表项/key:/文档标记。块标量在这类行前结束是正常的。
// 参数：content = 已去缩进的行文本。返回：true = 结构行。
static bool looksLikeYamlStructure(const std::string& content) {
    if (content.empty() || content[0] == '#' || content[0] == '-') return true;
    if (content == "---" || content == "...") return true;
    const size_t colon = content.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    if (colon + 1 >= content.size()) return true;
    return content[colon + 1] == ' ' || content[colon + 1] == '\t';
}

// 块标量被「缩进回退的行」截断时记诊断：那一行既不是 key: 也不是列表项 ⇒ 缩进丢了。
// 参数：lines/at = 终止行；diag = 诊断出参（已有内容时不覆盖）。
static void noteBlockEndedEarly(const std::vector<Line>& lines, int at, Diag* diag) {
    if (!diag || !diag->message.empty()) return;
    if (at < 0 || at >= (int)lines.size()) return;
    const Line& bl = lines[at];
    if (bl.content.empty() || looksLikeYamlStructure(bl.content)) return;
    diag->message = "块标量被这一行截断（它缩进回退了，但既不是 key: 也不是列表项）"
                    " ⇒ 上方整段文本少了一截，块里的占位符不会到达下游";
    diag->lineno = bl.lineno;
}

// 收集块标量正文：从 lines[start] 一路吃到「非空行缩进 <= parentIndent」或结尾。
// next 传出块结束后的新下标；folded 为真时按 `>` 语义折叠。返回**未经 scalar() 处理**的原样文本。
static std::string collectBlockLines(const std::vector<Line>& lines, int start, int parentIndent,
                                     int& next, bool folded, Diag* diag) {
    int blockIndent = -1;
    std::string block;
    next = start;
    while (next < (int)lines.size()) {
        const Line& bl = lines[next];
        if (bl.content.empty()) { block += "\n"; next++; continue; }
        if (bl.indent <= parentIndent) { noteBlockEndedEarly(lines, next, diag); break; }
        if (blockIndent < 0) blockIndent = bl.indent;
        if (bl.indent < blockIndent) { noteBlockEndedEarly(lines, next, diag); break; }
        int rel = bl.indent - blockIndent;
        if (rel < 0) rel = 0;
        std::string text = std::string(rel, ' ') + bl.content;
        // 🔴 块标量（| / |- / >）的正文是**字面量**：行首的 '#' **不是注释**，必须原样保留。
        //    （YAML 规范：注释只在块标量之外才成立。）
        //    老实现把行首 '#' 当注释吃掉 ⇒ compress.yaml 的 prompt 模板里
        //    「## 用户当前需求」「## 工具执行结果」两行小标题被吞 ⇒ 发给 LLM 的
        //    user 消息丢了结构，界面上「发给 LLM 的原文」也跟着残缺。
        block += text;
        block += "\n";
        next++;
    }
    return folded ? foldBlockLines(block) : block;
}

// 记一条「列表项缩进与基准不一致」的诊断（只记第一条，避免刷屏）。
// 参数：diag = 诊断出参；lineno = 行号；base = 基准缩进；actual = 实际缩进。
static void noteIndentMismatch(Diag* diag, int lineno, int base, int actual) {
    if (!diag || !diag->message.empty()) return;
    diag->message = "列表项缩进(" + std::to_string(actual) + ") 与本列表基准(" +
                    std::to_string(base) + ") 不一致 ⇒ 缩进写错了（已容错解析，数据未丢）";
    diag->lineno = lineno;
}

// 把一行 `- item` 收进数组（空项忽略）。
static void pushItem(const std::string& content, YamlValue* arr) {
    const std::string item = trim(content.substr(1));
    if (!item.empty()) arr->arr.push_back(scalar(item));
}

// 子数组：`key:`（值为空）后接 `- item` 行。
// 参数：parentIndent = 所属键的缩进；diag = 诊断出参（可空）；idx 进/出参（数组结束后停在下��行）。
// 🔴 缩进基准 = **首个列表项的缩进**；顶格错位的项也收进来（不丢数据）并记诊断。
static YamlValue parseChildArray(const std::vector<Line>& lines, int& idx, int parentIndent,
                                 Diag* diag) {
    YamlValue arr; arr.type = YamlValue::Arr;
    idx++;
    int first = idx;
    while (first < (int)lines.size()) {
        const std::string& c = lines[first].content;
        if (c.empty() || c[0] == '#') { ++first; continue; }
        break;
    }
    if (first >= (int)lines.size()) { idx = first; return arr; }
    const int baseIndent = lines[first].indent;
    if (baseIndent <= parentIndent) {
        noteIndentMismatch(diag, lines[first].lineno, baseIndent, baseIndent);
    }
    idx = first;
    while (idx < (int)lines.size()) {
        const Line& il = lines[idx];
        if (il.content.empty() || il.content[0] == '#') { idx++; continue; }
        const bool isItem = il.content[0] == '-';
        if (il.indent > baseIndent) {
            if (isItem) {
                noteIndentMismatch(diag, il.lineno, baseIndent, il.indent);
                pushItem(il.content, &arr);
                idx++;
                continue;
            }
            YamlValue im = parseMap(lines, idx, il.indent, diag);
            arr.arr.push_back(std::move(im));
            continue;
        }
        if (il.indent == baseIndent) {
            if (!isItem) break;
            pushItem(il.content, &arr);
            idx++;
            continue;
        }
        if (isItem && il.indent <= parentIndent) {
            noteIndentMismatch(diag, il.lineno, baseIndent, il.indent);
            pushItem(il.content, &arr);
            idx++;
            continue;
        }
        break;
    }
    return arr;
}

// 子映射：`key:`（值为空）后接更深缩进、且不以 `-` 开头的行。
// 调用方已确认 lines[idx+1].indent > parentIndent。
static YamlValue parseChildMap(const std::vector<Line>& lines, int& idx, Diag* diag) {
    int subIdx = idx + 1;
    YamlValue sub = parseMap(lines, subIdx, lines[subIdx].indent, diag);
    idx = subIdx;
    return sub;
}
// 把 `key: value` 行拆成 key / val（均已 trim）。不是 key:value 行返回 false。
static bool splitKeyValue(const std::string& c, std::string& key, std::string& val) {
    const size_t colon = c.find(':');
    if (colon == std::string::npos) return false;
    key = trim(c.substr(0, colon));
    val = trim(c.substr(colon + 1));
    return true;
}

// 块标量（`|` / `>`）的正文一律按**字面量**成值：不做行内注释剥离、不剥引号、不做类型推断。
// 🔴 不能复用 scalar()：它对整段文本跑 stripComment()，正文首字符是 '#'（如 compress.yaml 的
//    「## 用户当前需求」）时会被**从第 0 个字符整段截断** ⇒ 值变空（'#' 在块标量里是内容）。
static YamlValue blockScalarValue(const std::string& text) {
    YamlValue v;
    v.type = YamlValue::Str;
    v.str = trim(text);
    return v;
}

// 块标量（`|` / `>`）：key 为字段名，val 为冒号后的原值；命中则正文写入 map 并推进 idx。
// 判定用「先去行内注释 + trim」的副本，否则 `system_prompt: |   # 说明` 会判不出块标量。
static bool tryBlockScalar(const std::vector<Line>& lines, int& idx, int parentIndent,
                          const std::string& key, const std::string& val, YamlValue& map,
                          Diag* diag) {
    std::string probe = val;
    stripComment(probe);
    probe = trim(probe);
    if (!isBlockMarker(probe)) return false;
    int next = 0;
    const std::string block = collectBlockLines(lines, idx + 1, parentIndent, next, probe[0] == '>', diag);
    map.map[key] = blockScalarValue(block);
    idx = next;
    return true;
}

// 值为空 → 依下一行形态取子数组 / 子映射 / null；判空用去注释副本（`key:  # 说明` 不该当标量）。
// 🔴 判定「数组还是映射」时**必须跳过注释行与空行**：只盯紧邻下一行时，`key:` 后面跟一行注释
//    就会被判成映射 ⇒ 整个列表丢失（scheduler.yaml 的 allowed_tools 踩过 ⇒ 解析成空数组）。
static bool tryChildValue(const std::vector<Line>& lines, int& idx, int parentIndent,
                         const std::string& key, const std::string& val, YamlValue& map, Diag* diag) {
    std::string probe = val;
    stripComment(probe);
    if (!trim(probe).empty()) return false;
    int next = idx + 1;
    while (next < (int)lines.size()) {
        const std::string& c = lines[next].content;
        if (c.empty() || c[0] == '#') { ++next; continue; }
        break;
    }
    const bool deeper = (next < (int)lines.size() && lines[next].indent > parentIndent);
    const bool isItem = next < (int)lines.size() && lines[next].content[0] == '-';
    if (isItem) {
        // 🔴 即使列表项缩进**不比父键深**（写错了），也要**当作列表**去解析：
        //    否则这个键会被解析成 null ⇒ 白名单整个消失（模型那边「工具凭空不见了」）。
        //    parseChildArray 会记一条诊断并把顶格项也收进来（不丢数据）。
        map.map[key] = parseChildArray(lines, idx, parentIndent, diag);
    } else if (deeper) {
        map.map[key] = parseChildMap(lines, idx, diag);
    } else {
        map.map[key] = YamlValue{};
        idx++;
    }
    return true;
}

// 解析一个映射：从 lines[idx] 开始收集同级 key: 项，idx 推进到块结束后。
// 🔴 **遇到 `-` 开头的行不能 break**（老实现就是 break ⇒ 后面所有顶层键被整段吞掉且零报错）。
//    现在：`-` 行**跳过并继续**并记一条诊断；结束判据只有「缩进更浅」或「到文件末尾」。
static YamlValue parseMap(const std::vector<Line>& lines, int& idx, int parentIndent, Diag* diag) {
    YamlValue map; map.type = YamlValue::Map;
    while (idx < (int)lines.size()) {
        const Line& ln = lines[idx];
        if (ln.indent < parentIndent) break;
        if (ln.indent > parentIndent) { idx++; continue; }
        const std::string& c = ln.content;
        if (c.empty() || c[0] == '#') { idx++; continue; }
        if (c[0] == '-') {
            if (diag && diag->message.empty()) {
                diag->message = "这一行是列表项（'-' 开头），但它的缩进(" +
                                std::to_string(ln.indent) +
                                ") 与所在层级相同 ⇒ 它所属的列表被提前结束、后续键可能丢失";
                diag->lineno = ln.lineno;
            }
            idx++;
            continue;
        }

        std::string key, val;
        if (!splitKeyValue(c, key, val)) { idx++; continue; }
        if (tryBlockScalar(lines, idx, parentIndent, key, val, map, diag)) continue;
        if (tryChildValue(lines, idx, parentIndent, key, val, map, diag)) continue;
        map.map[key] = scalar(val);
        idx++;
    }
    return map;
}

} // namespace yaml_mini_detail

// 解析一段 YAML 文本 → 顶层值（期望为 Map；若空返回 Null）
// 带诊断的重载见下（diag 给出「缩进错位」这类「结果不对但没报错」的问题）。
inline YamlValue yaml_parse(const std::string& text, yaml_mini_detail::Diag* diag);

// 解析一段 YAML 文本 → 顶层值（期望为 Map；若空返回 Null）
inline YamlValue yaml_parse(const std::string& text) {
    return yaml_parse(text, nullptr);
}

// 解析一段 YAML 文本 → 顶层值，并把**诊断信息**交出去（缩进错位等「结果不对但没报错」的问题）。
// 参数：text = yaml 文本；diag = 出参（可空）；返回顶层值。
// 🔴 有了它，调用方就能把「列表缩进写错 ⇒ 后面的键全丢了」这种问题**报给人看**。
inline YamlValue yaml_parse(const std::string& text, yaml_mini_detail::Diag* diag) {
    auto lines = yaml_mini_detail::splitLines(text);
    if (lines.empty()) return YamlValue{};
    int idx = 0;
    while (idx < (int)lines.size()) {
        const std::string& c = lines[idx].content;
        if (c.empty() || c[0] == '#' || c == "---" || c == "...") { idx++; }
        else break;
    }
    if (idx >= (int)lines.size()) return YamlValue{};
    int base = lines[idx].indent;
    return yaml_mini_detail::parseMap(lines, idx, base, diag);
}

} // namespace agent
