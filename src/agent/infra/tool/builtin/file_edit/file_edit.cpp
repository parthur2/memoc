// builtin/file_edit/file_edit.cpp —— file_edit 的定义与执行：精确文本替换（可只改第一处或全改）。
#include "infra/tool/builtin/file_edit/file_edit.h"

#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/text_replace.h"
#include "../../../../../utils/support/text_util.h"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace agent::infra::builtin::file_edit {

namespace {

// 取布尔参数：布尔/数字/"true"/"false"/"1"/"0"/"yes"/"no" 都认（模型常把布尔写成字符串）。
// 参数：args = 模型给的参数；key = 参数名；def = 缺省值。返回：归一后的布尔值。
bool boolArg(const json_mini::Value& args, const char* key, bool def) {
    const json_mini::Value* v = args.get(key);
    if (!v) return def;
    if (v->type == json_mini::Value::Bool) return v->b;
    if (v->type == json_mini::Value::Number) return v->num != 0;
    if (v->type == json_mini::Value::String) {
        std::string s;
        for (char c : v->str) s += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        if (s == "true" || s == "1" || s == "yes" || s == "on") return true;
        if (s == "false" || s == "0" || s == "no" || s == "off") return false;
    }
    return def;
}

// 文本里的行数（按换行计）。
long long lineCount(const std::string& text) {
    long long n = 0;
    for (char c : text) {
        if (c == '\n') ++n;
    }
    if (!text.empty() && text.back() != '\n') ++n;
    return n;
}

// old_string 首行在文件里出现的行号（1 起，最多 10 个，逗号分隔）。
// 用途：区分「整段没对上（缩进/空白差）」与「连首行都没有（内容根本不是这段）」。
std::string firstLineHits(const std::string& content, const std::string& old_string) {
    const std::size_t nl = old_string.find('\n');
    const std::string first = (nl == std::string::npos) ? old_string : old_string.substr(0, nl);
    if (first.empty()) return std::string();
    std::vector<std::string> hits;
    std::size_t pos = 0;
    long long line_no = 0;
    while (pos <= content.size() && hits.size() < 10) {
        const std::size_t eol = content.find('\n', pos);
        const std::string line = (eol == std::string::npos) ? content.substr(pos)
                                                            : content.substr(pos, eol - pos);
        ++line_no;
        if (line.find(first) != std::string::npos) hits.push_back(std::to_string(line_no));
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }
    std::string out;
    for (std::size_t i = 0; i < hits.size(); ++i) {
        if (i) out += ",";
        out += hits[i];
    }
    return out;
}

// 读目标文件的全文（原始字节，不做编码转换 ⇒ 写回时文件编码不变）。
// 参数：abs = 绝对路径；text = 文件内容（出参）；err = 失败原因。返回：true = 读到。
bool readTarget(const std::string& abs, std::string* text, std::string* err) {
    std::ifstream f(memoc::util::utf8Path(abs), std::ios::binary);
    if (!f) {
        *err = "open failed: " + abs;
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    *text = ss.str();
    return true;
}

// 把改后内容写回目标文件（父目录不存在则先建）。
// 参数：abs = 绝对路径；text = 要写的内容；err = 失败原因。返回：true = 写成功。
bool writeTarget(const std::string& abs, const std::string& text, std::string* err) {
    if (!memoc::util::ensureParentDir(abs)) {
        *err = "mkdir parent failed: " + abs;
        return false;
    }
    std::ofstream f(memoc::util::utf8Path(abs), std::ios::binary | std::ios::trunc);
    if (!f) {
        *err = "open write failed: " + abs;
        return false;
    }
    f.write(text.data(), (std::streamsize)text.size());
    if (!f) {
        *err = "write failed: " + abs;
        return false;
    }
    return true;
}

// 做替换：默认只改第一处；replace_all=true 改该文件内所有出现。返回：实际命中数。
std::size_t applyReplace(std::string* text, const std::string& old_s, const std::string& new_s,
                         bool replace_all) {
    std::size_t hits = 0;
    if (replace_all) {
        memoc::util::replaceAllOccurrences(text, old_s, new_s, &hits);
        return hits;
    }
    const std::size_t pos = text->find(old_s);
    if (pos == std::string::npos) return 0;
    text->replace(pos, old_s.size(), new_s);
    return 1;
}

// 替换文件里的一段文本：读 → 替换 → 写回；任一步失败都报错（文件保持原样）。
// 参数：ctx = 会话上下文；path_in = 目标路径；old_s/new_s = 被替换串与替换串；
//       replace_all = 是否全改；matches = 实际替换处数（出参）；content = 改后全文（出参）。
ToolResult editFile(const AgentContext& ctx, const std::string& path_in, const std::string& old_s,
                    const std::string& new_s, bool replace_all, std::size_t* matches,
                    std::string* content) {
    ToolResult r;
    std::string abs;
    std::string err;
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, &abs, &err)) {
        r.ok = false;
        r.error = err;
        return r;
    }
    std::string text;
    if (!readTarget(abs, &text, &err)) {
        r.ok = false;
        r.error = err;
        return r;
    }
    const std::size_t hits = applyReplace(&text, old_s, new_s, replace_all);
    if (hits == 0) {
        r.ok = false;
        r.error = "old_string not found";
        r.meta.emplace_back("file_lines", std::to_string(lineCount(text)));
        const std::string hit_lines = firstLineHits(text, old_s);
        if (!hit_lines.empty()) r.meta.emplace_back("first_line_hits", hit_lines);
        return r;
    }
    if (!writeTarget(abs, text, &err)) {
        r.ok = false;
        r.error = err;
        return r;
    }
    if (matches) *matches = hits;
    if (content) *content = text;
    r.ok = true;
    return r;
}

}  // namespace

ToolDef def() {
    return {"file_edit",
            "改文件：按精确文本替换文件里的一段内容。old_string 必须与文件里的内容**一字不差**"
            "（含缩进、空格、换行），对不上会失败。默认只替换**第一处**；"
            "要改掉文件内所有相同片段，把 replace_all 设为 true"
            "（仍只作用于 path 指定的**这一个文件**，不会跨文件）。"
            "回执会报实际替换了几处，以及改后全文的非空白字符数。",
            R"({"type":"object","properties":{)"
            R"("path":{"type":"string","description":"要改的文件（相对项目根的正斜杠路径）"},)"
            R"("old_string":{"type":"string","description":"要被替换的原文，必须与文件里的内容一字不差（含缩进与换行）"},)"
            R"("new_string":{"type":"string","description":"替换成的新文本"},)"
            R"("replace_all":{"type":"boolean","description":"是否替换该文件内 old_string 的所有出现（默认 false = 只改第一处）","default":false})"
            R"(},"required":["path","old_string","new_string"]})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_edit") {
        ToolResult r;
        r.ok = false;
        r.error = "unknown builtin: " + tc.name;
        return r;
    }
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        ToolResult r;
        r.ok = false;
        r.error = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return r;
    }
    const json_mini::Value* v_path = args.get("path");
    const json_mini::Value* v_old = args.get("old_string");
    const json_mini::Value* v_new = args.get("new_string");
    const std::string path_in = v_path ? v_path->asString() : std::string();
    const std::string old_s = v_old ? v_old->asString() : std::string();
    const std::string new_s = v_new ? v_new->asString() : std::string();
    if (old_s.empty()) {
        ToolResult r;
        r.ok = false;
        r.error = "old_string empty";
        return r;
    }
    const bool replace_all = boolArg(args, "replace_all", false);
    std::size_t matches = 0;
    std::string content;
    ToolResult r = editFile(ctx, path_in, old_s, new_s, replace_all, &matches, &content);
    if (!r.ok) return r;
    r.output = "edited " + std::to_string(matches) +
               (matches == 1 ? " occurrence (" : " occurrences (") +
               std::to_string(memoc::util::utf8NonSpaceCharCount(content)) + " non-space chars)";
    r.meta.emplace_back("chars", std::to_string(memoc::util::utf8CharCount(content)));
    r.meta.emplace_back("matches", std::to_string(matches));
    r.meta.emplace_back("replace_all", replace_all ? "true" : "false");
    return r;
}

}  // namespace agent::infra::builtin::file_edit
