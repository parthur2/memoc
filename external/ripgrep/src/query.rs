//! 参数解析、模式编译与单文件探测（结构拆分，逻辑不变）。

use crate::support::detect::is_utf8_like;
use crate::support::fsutil::{glob_match, relative_hit_path};
use crate::types::{Query, DEFAULT_MAX_MATCHES, MAX_CONTEXT, MAX_MAX_MATCHES};
use grep_matcher::LineTerminator;
use grep_regex::{RegexMatcher, RegexMatcherBuilder};
use grep_searcher::{BinaryDetection, Encoding, SearcherBuilder};
use serde_json::Value;
use std::fs::File;
use std::io::Read;
use std::path::Path;

/// 读一个数值参数：JSON 数字、数字字符串都认（模型常把整数写成字符串）。
/// 参数：params = 请求 JSON；key = 参数名。返回：解析出的值（没有或认不出 → None）。
fn num_param(params: &Value, key: &str) -> Option<u64> {
    let raw = params.get(key)?;
    if let Some(v) = raw.as_u64() {
        return Some(v);
    }
    if let Some(v) = raw.as_f64() {
        return float_to_u64(v);
    }
    let s = raw.as_str()?.trim();
    if let Ok(v) = s.parse::<u64>() {
        return Some(v);
    }
    float_to_u64(s.parse::<f64>().ok()?)
}

/// 浮点数转无符号整数：负数 / 非整数 / 越界一律不认（当没给这个参数）。
fn float_to_u64(v: f64) -> Option<u64> {
    if !v.is_finite() || v < 0.0 || v.fract() != 0.0 || v > u64::MAX as f64 {
        return None;
    }
    Some(v as u64)
}

/// 把参数值压成一句话（说明里回显模型给的值，最多 40 字）。
fn brief(v: &Value) -> String {
    let s = match v {
        Value::String(s) => s.clone(),
        other => other.to_string(),
    };
    if s.chars().count() > 40 {
        let head: String = s.chars().take(40).collect();
        return format!("{head}…");
    }
    s
}

/// 读布尔参数：缺省取默认值；给了但不是布尔值 → 留痕后按默认值执行。
/// 参数：params = 请求 JSON；key = 参数名；default = 缺省值；note = 说明（追加）。
fn bool_param(params: &Value, key: &str, default: bool, note: &mut Vec<String>) -> bool {
    let Some(raw) = params.get(key) else {
        return default;
    };
    match raw.as_bool() {
        Some(v) => v,
        None => {
            note.push(format!(
                "{key}={} 不是布尔值（要 true / false），已按默认 {default} 执行",
                brief(raw)
            ));
            default
        }
    }
}

/// 读 max_matches：默认 100，夹在 1..=1000。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn max_matches_param(params: &Value, note: &mut Vec<String>) -> usize {
    let Some(raw) = params.get("max_matches") else {
        return DEFAULT_MAX_MATCHES;
    };
    let Some(v) = num_param(params, "max_matches") else {
        note.push(format!(
            "max_matches={} 不是数字，已按默认 {DEFAULT_MAX_MATCHES} 执行",
            brief(raw)
        ));
        return DEFAULT_MAX_MATCHES;
    };
    let want = usize::try_from(v).unwrap_or(usize::MAX);
    let clamped = want.clamp(1, MAX_MAX_MATCHES);
    if clamped != want {
        note.push(format!("max_matches={v} 超出允许范围，已按 {clamped} 执行"));
    }
    clamped
}

/// 读取 context：缺省 0（非整数一律按 0），夹在 0..=MAX_CONTEXT。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn context_param(params: &Value, note: &mut Vec<String>) -> usize {
    let Some(raw) = params.get("context") else {
        return 0;
    };
    let Some(v) = num_param(params, "context") else {
        note.push(format!("context={} 不是数字，已按默认 0 执行", brief(raw)));
        return 0;
    };
    let want = usize::try_from(v).unwrap_or(usize::MAX);
    let capped = want.min(MAX_CONTEXT);
    if capped != want {
        note.push(format!("context={v} 超出允许范围，已按 {capped} 执行"));
    }
    capped
}

/// 读取 offset：缺省 0（非整数 / 负数一律按 0）。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn offset_param(params: &Value, note: &mut Vec<String>) -> usize {
    let Some(raw) = params.get("offset") else {
        return 0;
    };
    let Some(v) = num_param(params, "offset") else {
        note.push(format!(
            "offset={} 不是非负整数，已按默认 0 执行",
            brief(raw)
        ));
        return 0;
    };
    usize::try_from(v).unwrap_or(usize::MAX)
}

/// 读取 start_line：缺省 0 = 不过滤（0 是「没有这道闸」的哨兵）。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn start_line_param(params: &Value, note: &mut Vec<String>) -> usize {
    let Some(raw) = params.get("start_line") else {
        return 0;
    };
    let Some(v) = num_param(params, "start_line") else {
        note.push(format!(
            "start_line={} 不是非负整数，已按默认 0 执行",
            brief(raw)
        ));
        return 0;
    };
    usize::try_from(v).unwrap_or(usize::MAX)
}

/// 读取 include：字符串（逗号分隔）或字符串数组，产出已降小写的 glob 列表。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn include_param(params: &Value, note: &mut Vec<String>) -> Vec<String> {
    let Some(raw) = params.get("include") else {
        return Vec::new();
    };
    let mut segs: Vec<&str> = Vec::new();
    match raw {
        Value::String(s) => segs.push(s),
        Value::Array(items) => segs.extend(items.iter().filter_map(|it| it.as_str())),
        _ => {
            note.push(format!(
                "include={} 不是字符串或字符串数组，已按不过滤处理",
                brief(raw)
            ));
            return Vec::new();
        }
    };
    segs.iter()
        .flat_map(|s| s.split(','))
        .map(|p| p.trim().to_lowercase())
        .filter(|p| !p.is_empty())
        .collect()
}

/// 这个候选文件是否通过 include 过滤（文件名 ∨ 相对搜索根路径，任一命中即通过）。
/// 参数：include = glob 列表；root = 相对基准目录；path = 候选文件全路径。
pub fn include_hit(include: &[String], root: &Path, path: &Path) -> bool {
    if include.is_empty() {
        return true;
    }
    let Some(name) = path.file_name() else {
        return true;
    };
    let name = name.to_string_lossy().to_lowercase();
    let rel = relative_hit_path(root, path).to_lowercase();
    include
        .iter()
        .any(|pat| glob_match(pat, &name) || glob_match(pat, &rel))
}

/// 读取 filter_ignored：缺省 true（过滤 .gitignore 命中的内容与二进制文件）。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn filter_ignored_param(params: &Value, note: &mut Vec<String>) -> bool {
    bool_param(params, "filter_ignored", true, note)
}

/// 读取 exclude：字符串（逗号分隔）或字符串数组，产出排除项列表。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn exclude_param(params: &Value, note: &mut Vec<String>) -> Vec<String> {
    let Some(raw) = params.get("exclude") else {
        return Vec::new();
    };
    let mut segs: Vec<&str> = Vec::new();
    match raw {
        Value::String(s) => segs.push(s),
        Value::Array(items) => segs.extend(items.iter().filter_map(|it| it.as_str())),
        _ => {
            note.push(format!(
                "exclude={} 不是字符串或字符串数组，已按不过滤处理",
                brief(raw)
            ));
            return Vec::new();
        }
    };
    segs.iter()
        .flat_map(|s| s.split(','))
        .map(|p| p.trim().replace('\\', "/"))
        .filter(|p| !p.is_empty())
        .map(|p| p.trim_end_matches('/').to_string())
        .filter(|p| !p.is_empty())
        .collect()
}

/// 这个候选文件是否被 exclude 排除（相对路径前缀 / 文件名 glob 任一命中即排除）。
/// 参数：exclude = 排除项列表；root = 相对基准目录；path = 候选文件全路径。
pub fn exclude_hit(exclude: &[String], root: &Path, path: &Path) -> bool {
    if exclude.is_empty() {
        return false;
    }
    let rel = relative_hit_path(root, path).to_lowercase();
    let name = path
        .file_name()
        .map(|n| n.to_string_lossy().to_lowercase())
        .unwrap_or_default();
    exclude.iter().any(|pat| {
        let p = pat.to_lowercase();
        rel == p || rel.starts_with(&format!("{p}/")) || glob_match(&p, &name) || glob_match(&p, &rel)
    })
}

/// 编译模式串并装配 Query（编译失败给出模型能直接执行的修法）。
/// 参数：params = 请求 JSON。
pub fn build_query(params: &Value) -> Result<Query, String> {
    let mut note: Vec<String> = Vec::new();
    let matcher = compile_matcher(params, &mut note)?;
    let (searcher, context) = build_searcher(params, &mut note);
    Ok(Query {
        matcher,
        builder: searcher,
        offset: offset_param(params, &mut note),
        max_matches: max_matches_param(params, &mut note),
        context,
        start_line: start_line_param(params, &mut note),
        include: include_param(params, &mut note),
        filter_ignored: filter_ignored_param(params, &mut note),
        exclude: exclude_param(params, &mut note),
        ignored: note,
    })
}

/// 校验 pattern 并编译成 matcher（默认正则，literal = true 走 fixed_strings）。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn compile_matcher(params: &Value, note: &mut Vec<String>) -> Result<RegexMatcher, String> {
    let raw = params
        .get("pattern")
        .and_then(|v| v.as_str())
        .ok_or_else(|| "[missing_param] Missing 'pattern' parameter：必填参数缺失。".to_string())?;
    if raw.is_empty() {
        return Err(
            "[empty_pattern] 'pattern' 是空串：空模式会匹配每一行，等于把整个文件倒出来。\
             请给出要检索的实际文本或正则。"
                .to_string(),
        );
    }
    let literal = bool_param(params, "literal", false, note);
    let case_sensitive = bool_param(params, "case_sensitive", true, note);

    let mut builder = RegexMatcherBuilder::new();
    builder.case_insensitive(!case_sensitive);
    if literal {
        builder.fixed_strings(true);
    }
    builder.build(raw).map_err(|e| {
        format!(
            "[invalid_pattern] 正则编译失败：{e}。\
             本工具的 'pattern' 是**正则**（Rust regex 语法）：\
             要按字面量搜索请加 literal: true，或转义元字符（\\( \\) \\{{ \\}} \\[ \\] \\. \\* \\+ \\? \\| \\^ \\$）；\
             注意本引擎不支持反向引用与前后查找（(?!…) / (?<=…)）。"
        )
    })
}

/// 装配 searcher，并回报 context（Query.context 需要同一个值）。
/// 参数：params = 请求 JSON；note = 参数没生效时的说明（追加）。
fn build_searcher(params: &Value, note: &mut Vec<String>) -> (SearcherBuilder, usize) {
    let mut searcher = SearcherBuilder::new();
    searcher.line_number(true);
    // 🔴 filter_ignored=false ⇒ 连二进制一起搜 ⇒ 不能用 NUL 提前退出（否则扫到一半就停）。
    if filter_ignored_param(params, note) {
        searcher.binary_detection(BinaryDetection::quit(b'\x00'));
    }
    searcher.memory_map(grep_searcher::MmapChoice::never());

    let context = context_param(params, note);
    if context > 0 {
        searcher.before_context(context);
        searcher.after_context(context);
    }
    (searcher, context)
}

/// 读文件前缀（短读时如实返回，不补零）。
/// 参数：file = 已打开的文件；n = 最多读取字节数。
pub fn read_prefix(file: &mut File, n: usize) -> std::io::Result<Vec<u8>> {
    let mut buf = vec![0u8; n];
    let mut filled = 0;
    while filled < n {
        match file.read(&mut buf[filled..]) {
            Ok(0) => break,
            Ok(k) => filled += k,
            Err(ref e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        }
    }
    buf.truncate(filled);
    Ok(buf)
}

/// 按文件自己的换行风格决定 searcher 的行终止符（计数式判定）。
/// 参数：prefix = 文件前缀字节。
pub fn detect_line_terminator(prefix: &[u8]) -> LineTerminator {
    let mut crlf = 0usize;
    let mut lf = 0usize;
    for (i, b) in prefix.iter().enumerate() {
        if *b == b'\n' {
            if i > 0 && prefix[i - 1] == b'\r' {
                crlf += 1;
            } else {
                lf += 1;
            }
        }
    }
    if crlf > lf {
        LineTerminator::crlf()
    } else {
        LineTerminator::byte(b'\n')
    }
}

/// 探测到非 UTF-8 但拿不到可用编码时的回退标签（按原字节搜）。
fn fallback_label() -> &'static str {
    "utf-8"
}

/// 决定这个文件按什么编码搜：像 UTF-8 就按原字节搜，否则探测后流式转码。
/// 参数：prefix = 文件前缀字节。
pub fn pick_encoding(prefix: &[u8]) -> (String, Option<Encoding>) {
    if is_utf8_like(prefix) {
        return ("utf-8".to_string(), None);
    }
    let mut det = chardetng::EncodingDetector::new();
    det.feed(prefix, true);
    let guessed = det.guess(None, true);
    let label = guessed.name().to_ascii_lowercase();
    if label == "utf-8" {
        return (label, None);
    }
    match Encoding::new(guessed.name()) {
        Ok(enc) => (label, Some(enc)),
        Err(_) => (fallback_label().to_string(), None),
    }
}
