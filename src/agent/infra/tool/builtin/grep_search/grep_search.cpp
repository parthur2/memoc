// builtin/grep_search/grep_search.cpp —— grep_search 的定义与执行：加载 memoc_grep.dll 并转发检索请求。
#include "infra/tool/builtin/grep_search/grep_search.h"

#include "infra/tool/builtin/grep_search/grep_cache.h"

#include "../../../../../utils/support/ctx_limit.h"
#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/md5.h"
#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/text_util.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace agent::infra::builtin::grep_search {

namespace {

constexpr const char* kToolName = "grep_search";
constexpr const char* kDllNameWin = "memoc_grep.dll";
constexpr const char* kDllNamePosix = "libmemoc_grep.so";

/// Rust 引擎的 C ABI 签名：入参请求 JSON，出参堆分配响应字符串。
using SearchFn = int (*)(const char*, char**);
using FreeFn = void (*)(char*);

/// 引擎句柄：加载一次，之后所有调用复用。
struct Engine {
    void* handle = nullptr;
    SearchFn search = nullptr;
    FreeFn free = nullptr;
    std::string load_error;
};

/// 本进程 exe 所在目录（不含文件名，末尾带分隔符）。
std::string exeDir() {
#ifdef _WIN32
    wchar_t buf[2048];
    DWORD n = GetModuleFileNameW(nullptr, buf, 2048);
    if (n == 0 || n >= 2048) return std::string();
    std::wstring w(buf, n);
    size_t p = w.find_last_of(L"\\/");
    if (p == std::wstring::npos) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                  nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), len, nullptr, nullptr);
    return out.substr(0, p + 1);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return std::string();
    buf[n] = '\0';
    std::string s(buf);
    size_t p = s.find_last_of('/');
    return p == std::string::npos ? std::string() : s.substr(0, p + 1);
#endif
}

/// 引擎 DLL 的绝对路径（可用 MEMOC_GREP_DLL 覆盖，便于测试与多套部署）。
std::string dllPath() {
    if (const char* env = std::getenv("MEMOC_GREP_DLL")) {
        if (env[0] != '\0') return std::string(env);
    }
#ifdef _WIN32
    const char* name = kDllNameWin;
#else
    const char* name = kDllNamePosix;
#endif
    return exeDir() + name;
}

/// UTF-8 串 → 宽串（Windows 加载 DLL 用，避免非 ASCII 路径被按 ACP 解释）。
#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), len);
    return out;
}
#endif

/// 加载引擎 DLL 并解析导出符号。
Engine loadEngine() {
    Engine e;
    const std::string path = dllPath();
#ifdef _WIN32
    const std::wstring wpath = utf8ToWide(path);
    e.handle = (void*)LoadLibraryW(wpath.c_str());
    if (!e.handle) {
        e.load_error = "LoadLibrary 失败（GetLastError=" + std::to_string(GetLastError()) + "）";
        return e;
    }
    e.search = (SearchFn)GetProcAddress((HMODULE)e.handle, "memoc_grep_search");
    e.free = (FreeFn)GetProcAddress((HMODULE)e.handle, "memoc_grep_free");
#else
    e.handle = dlopen(path.c_str(), RTLD_NOW);
    if (!e.handle) {
        const char* err = dlerror();
        e.load_error = err ? err : "dlopen 失败";
        return e;
    }
    e.search = (SearchFn)dlsym(e.handle, "memoc_grep_search");
    e.free = (FreeFn)dlsym(e.handle, "memoc_grep_free");
#endif
    if (!e.search || !e.free) {
        e.load_error = "DLL 缺少导出符号 memoc_grep_search / memoc_grep_free";
    }
    return e;
}

/// 进程级引擎单例（函数内 static 初始化是线程安全的）。
Engine& engine() {
    static Engine e = loadEngine();
    return e;
}

/// 去掉路径末尾的目录分隔符后的父目录（字符串切分，避免窄字符路径转换问题）。
std::string parentDir(const std::string& path) {
    size_t p = path.find_last_of("/\\");
    if (p == std::string::npos) return std::string();
    return path.substr(0, p + 1);
}

/// 解析搜索根：相对路径按项目目录解析，绝对路径必须落在项目目录内。
/// 参数：ctx = 会话上下文；path_in = 模型给的 path 参数；err = 失败原因（成功时为空）。
std::string resolveRoot(const AgentContext& ctx, const std::string& path_in, std::string* err) {
    if (path_in.empty()) {
        if (ctx.project_dir.empty()) {
            *err = "[missing_root] 没有可搜索的目录：本次会话未绑定项目目录。";
            return std::string();
        }
        return ctx.project_dir;
    }
    std::string abs;
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, &abs, err)) {
        *err = "[path_escapes_project] " + *err;
        return std::string();
    }
    return abs;
}

/// 命中路径的相对基准：目录模式 = 搜索根；单文件模式 = 项目目录（否则退化成裸文件名）。
std::string displayRootFor(const AgentContext& ctx, const std::string& root) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(memoc::util::utf8Path(root), ec)) return root;
    if (!ctx.project_dir.empty()) return ctx.project_dir;
    return parentDir(root);
}

/// 把一个可选参数原样搬到请求里（模型没给就不带这个键）。
void copyOpt(json_mini::Value& req, const json_mini::Value& args, const char* key) {
    const json_mini::Value* v = args.get(key);
    if (v) req.obj[key] = *v;
}

/// 排除项归一化：字符串（逗号分隔）或字符串数组 → 字符串数组（去空白、去空项）。
json_mini::Value normalizeExclude(const json_mini::Value& args) {
    json_mini::Value out = json_mini::Value::makeArray();
    const json_mini::Value* raw = args.get("exclude");
    if (!raw) return out;
    std::vector<std::string> segs;
    if (raw->type == json_mini::Value::String) {
        segs.push_back(raw->str);
    } else if (raw->type == json_mini::Value::Arr) {
        for (const auto& it : raw->arr) {
            if (it.type == json_mini::Value::String) segs.push_back(it.str);
        }
    }
    for (const std::string& s : segs) {
        std::size_t b = 0;
        std::size_t e = s.size();
        while (b < e && std::isspace((unsigned char)s[b])) ++b;
        while (e > b && std::isspace((unsigned char)s[e - 1])) --e;
        const std::string one = s.substr(b, e - b);
        if (!one.empty()) out.arr.push_back(json_mini::Value::makeString(one));
    }
    return out;
}

/// 把模型给的参数组装成引擎请求 JSON。
std::string buildRequest(const AgentContext& ctx, const json_mini::Value& args, std::string* err) {
    const json_mini::Value* v_path = args.get("path");
    const std::string path_in = v_path ? v_path->asString() : std::string();
    std::string root = resolveRoot(ctx, path_in, err);
    if (!err->empty()) return std::string();

    json_mini::Value req = json_mini::Value::makeObject();
    req.obj["root"] = json_mini::Value::makeString(root);
    req.obj["display_root"] = json_mini::Value::makeString(displayRootFor(ctx, root));

    const json_mini::Value* v_pattern = args.get("pattern");
    if (v_pattern && v_pattern->type == json_mini::Value::String) {
        req.obj["pattern"] = json_mini::Value::makeString(v_pattern->str);
    }
    copyOpt(req, args, "literal");
    copyOpt(req, args, "case_sensitive");
    copyOpt(req, args, "context");
    copyOpt(req, args, "max_matches");
    copyOpt(req, args, "offset");
    copyOpt(req, args, "include");
    const json_mini::Value* v_fi = args.get("filter_ignored");
    const bool filter_ignored = (v_fi && v_fi->type == json_mini::Value::Bool) ? v_fi->b : true;
    req.obj["filter_ignored"] = json_mini::Value::makeBool(filter_ignored);
    const json_mini::Value excl = normalizeExclude(args);
    json_mini::Value excludes = (excl.type == json_mini::Value::Arr) ? excl
                                                                     : json_mini::Value::makeArray();
    excludes.arr.push_back(json_mini::Value::makeString(builtin::grep_cache::kCacheDirRel));
    req.obj["exclude"] = excludes;
    return json_mini::dump(req);
}

/// 引擎响应里的结果正文 → 超限就落缓存，并改写成「凭短码去读」的指引。
void applyCacheGate(const AgentContext& ctx, const std::string& req_json, ToolResult* r) {
    if (!r || !r->ok) return;
    const long long limit = memoc::util::toolOutputLimitBytes(ctx.llm.context_window);
    if ((long long)r->output.size() <= limit) return;
    const std::string dir = builtin::grep_cache::cacheDir(ctx.project_dir);
    const std::string key = memoc::util::md5Short(req_json, 8);
    std::string err;
    const std::string saved = builtin::grep_cache::write(dir, key, r->output, &err);
    if (saved.empty()) {
        r->output = memoc::util::utf8Truncate(r->output, (std::size_t)limit);
        r->meta.emplace_back("cache_error", err);
        return;
    }
    const long long total = (long long)r->output.size();
    std::string tip = "[grep_search 结果过大，已存入缓存]\n";
    tip += "cache_id=" + saved + "\n";
    tip += "total_bytes=" + std::to_string(total) + "\n";
    tip += "limit_bytes=" + std::to_string(limit) + "\n";
    tip += "取用方法：调用 grep_read 工具，参数 cache_id=\"" + saved +
           "\"、offset=0（起始字节偏移）、limit=" + std::to_string(limit) +
           "（本次取多少字节）；\n";
    tip += "翻页：下一次 offset 递增 limit，直到取完整份结果。\n";
    tip += "（缓存目录 " + dir + "，超过 1 天自动清理。）";
    r->output = tip;
    r->meta.emplace_back("cache_id", saved);
    r->meta.emplace_back("cache_bytes", std::to_string(total));
    r->meta.emplace_back("limit_bytes", std::to_string(limit));
}

/// 从引擎响应里取一个标量字段（转成字符串；没有则返回空串）。
std::string scalarField(const json_mini::Value& v, const char* key) {
    const json_mini::Value* p = v.get(key);
    if (!p) return std::string();
    if (p->type == json_mini::Value::Number) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%g", p->num);
        return buf;
    }
    if (p->type == json_mini::Value::Bool) return p->b ? "true" : "false";
    return std::string();
}

/// 把引擎响应里的字符串数组拼成一段文字（没有或不是数组 → 空串）。
std::string arrayField(const json_mini::Value& v, const char* key) {
    const json_mini::Value* p = v.get(key);
    if (!p || p->type != json_mini::Value::Arr) return std::string();
    std::string out;
    for (const auto& it : p->arr) {
        if (it.type != json_mini::Value::String) continue;
        if (!out.empty()) out += "；";
        out += it.str;
    }
    return out;
}

/// 把引擎响应 JSON 映射成 ToolResult。
ToolResult toToolResult(const std::string& resp) {
    ToolResult r;
    json_mini::Value v;
    try {
        v = json_mini::parse(resp);
    } catch (const std::exception& e) {
        r.ok = false;
        r.error = std::string("[grep_bad_response] 引擎响应无法解析：") + e.what();
        return r;
    }
    const json_mini::Value* v_ok = v.get("ok");
    const bool ok = v_ok && v_ok->type == json_mini::Value::Bool && v_ok->b;
    const json_mini::Value* v_err = v.get("error");
    const std::string err = v_err ? v_err->asString() : std::string();
    if (!ok) {
        r.ok = false;
        r.error = err.empty() ? "[grep_failed] 检索失败（引擎未给出原因）。" : err;
        return r;
    }
    const json_mini::Value* v_out = v.get("output");
    r.ok = true;
    r.output = v_out ? v_out->asString() : std::string();
    const char* kMetaKeys[] = {"returned", "scanned_files", "skipped_binary", "skipped_large",
                               "unreadable", "timed_out", "truncated", "next_offset", "offset"};
    for (const char* key : kMetaKeys) {
        const std::string val = scalarField(v, key);
        if (!val.empty()) r.meta.emplace_back(key, val);
    }
    const std::string ignored = arrayField(v, "ignored_params");
    if (!ignored.empty()) r.meta.emplace_back("ignored_params", ignored);
    return r;
}

/// 执行一次检索：加载引擎 → 组装请求 → 调 C ABI → 映射结果。
ToolResult runGrep(const AgentContext& ctx, const ToolCall& tc) {
    ToolResult r;
    Engine& e = engine();
    if (!e.search || !e.free) {
        r.ok = false;
        r.error = "[grep_unavailable] 内容检索引擎未就绪（" + e.load_error +
                  "，DLL：" + dllPath() + "）。请重新构建：scripts\\buildall.bat。";
        return r;
    }
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        r.ok = false;
        r.error = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return r;
    }
    std::string err;
    const std::string req = buildRequest(ctx, args, &err);
    if (!err.empty()) {
        r.ok = false;
        r.error = err;
        return r;
    }
    char* out = nullptr;
    const int rc = e.search(req.c_str(), &out);
    if (rc != 0 || !out) {
        r.ok = false;
        r.error = "[grep_failed] 检索引擎调用失败（返回码 " + std::to_string(rc) + "）。";
        return r;
    }
    const std::string resp(out);
    e.free(out);
    ToolResult mapped = toToolResult(resp);
    applyCacheGate(ctx, req, &mapped);
    return mapped;
}

}  // namespace

bool available() {
    Engine& e = engine();
    return e.search != nullptr && e.free != nullptr;
}

std::vector<ToolDef> defs() {
    return {
        {"grep_search",
         "按内容搜文件：按内容检索项目文件（grep）。返回首行统计头（匹配 N 处 / 文件 M 个 / 用时 T ms），"
         "随后每行一条命中，形如 `path:line: text` —— path 是**相对搜索根**的正斜杠路径"
         "（如 `src/main.rs`），与 file_read / file_edit 的入参同形，可直接回喂。"
         "要搜单个文件时把 path 指向它：目录扫描的 2 MiB 体积上限不适用（上限放宽到 64 MiB）。"
         "pattern 默认按**正则**解释（Rust regex 语法）；要按字面量搜就加 literal: true。"
         "默认区分大小写（case_sensitive: false 可关）。"
         "用 context: N 可带上命中行前后各 N 行上下文（上限 10），上下文行以 `path-line- text` 形式给出，"
         "不计入 max_matches。用 include 收窄候选文件（glob 列表，对文件名与相对路径各试一次，大小写不敏感，"
         "只支持 * 与 ?，* 会跨过 /）。"
         "结果上限 max_matches（默认 100，最大 1000），可用 offset + next_offset 翻页。"
         "默认**过滤 .gitignore 命中的内容与二进制文件**；要连这些一起搜，把 filter_ignored 设为 false。"
         "用 exclude 可再排除指定的路径或文件（字符串或字符串数组，如 \"src/vendor\"、\"*.log\"）。"
         "会被跳过的内容：噪声目录（node_modules / target / dist / build / .git 等）、"
         "二进制文件（已知二进制扩展名，或含 NUL 字节）、超过 2 MiB 的文件；"
         "跳过数量分别在 skipped_binary / skipped_large 里报出，漏掉的内容不会无迹可寻。"
         "超长行按 400 字节裁剪并标注，完整内容请用 file_read 按行号读取。"
         "结果超过上限时不会整段塞给你：正文会存进缓存，"
         "并给出 cache_id 与 grep_read 的取用方法（按 offset/limit 分页读回）。",
         R"({"type":"object","properties":{)"
         R"("pattern":{"type":"string","description":"要检索的模式（默认按正则解释，Rust regex 语法）"},)"
         R"("path":{"type":"string","description":"搜索路径（相对项目目录或绝对路径，必须落在项目目录内；省略 = 项目根）。指向单个文件时不受 2 MiB 体积上限约束"},)"
         R"("max_matches":{"type":"integer","description":"本次最多返回多少条匹配（默认 100，最大 1000）","default":100},)"
         R"("offset":{"type":"integer","description":"跳过前 N 条匹配再返回（配合 next_offset 翻页）","default":0},)"
         R"("case_sensitive":{"type":"boolean","description":"是否区分大小写（默认 true）","default":true},)"
         R"("literal":{"type":"boolean","description":"把 pattern 当字面量而不是正则（默认 false）","default":false},)"
         R"("context":{"type":"integer","description":"命中行前后各带几行上下文（默认 0，最大 10）；上下文行以 `path-line- text` 形式返回且不计入 max_matches","default":0},)"
         R"("include":{"type":["string","array"],"items":{"type":"string"},"description":"只搜匹配这些 glob 的文件：字符串（逗号分隔，如 `*.rs,*.js`）或字符串数组（如 `[\"*.rs\",\"src/*.tsx\"]`）。每个 glob 大小写不敏感地对文件名与相对搜索根的路径各试一次，任一命中即保留；只支持 * 与 ?，整体匹配整串，* 会跨过 /（`src/*.rs` 也命中 `src/sub/deep.rs`）。默认 * = 不过滤"},)"
         R"("filter_ignored":{"type":"boolean","description":"是否过滤 .gitignore 命中的内容与二进制文件（默认 true = 过滤；false = 连这些一起搜）","default":true},)"
         R"("exclude":{"type":["string","array"],"items":{"type":"string"},"description":"额外排除的路径或文件：字符串（逗号分隔）或字符串数组。相对搜索根的路径按「该路径及其子目录」排除；也支持对文件名/相对路径做 glob 匹配（如 `*.log`）"})"
         R"(},"required":["pattern"]})",
         "path"},
    };
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != kToolName) {
        ToolResult r;
        r.ok = false;
        r.error = "unknown builtin: " + tc.name;
        return r;
    }
    return runGrep(ctx, tc);
}

}  // namespace agent::infra::builtin::grep_search
