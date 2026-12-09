//! 列宽裁剪、翻页指针与输出渲染（结构拆分，逻辑不变）。

use crate::types::{Hit, MAX_OUTPUT_COLUMNS};
use grep_matcher::Matcher;
use grep_regex::RegexMatcher;
use std::collections::BTreeSet;

/// 超长行的显示窗口：以命中为中心裁，而不是一律从头截（截断的目的是控体积，不是丢内容）。
/// 参数：line = 整行文本；matcher = 模式（用于定位命中）；max = 窗口字节上限。
pub fn clip_columns(line: &str, matcher: &RegexMatcher, max: usize) -> String {
    if line.len() <= max {
        return line.to_string();
    }
    let hit_at = matcher
        .find(line.as_bytes())
        .ok()
        .flatten()
        .map(|m| m.start())
        .filter(|&at| at >= max)
        .unwrap_or(0);
    let from = if hit_at == 0 {
        0
    } else {
        floor_char_boundary(line, hit_at - max / 4)
    };
    let to = ceil_char_boundary(line, (from + max).min(line.len()));

    let mut shown = String::with_capacity(max + 64);
    if from > 0 {
        shown.push_str(&format!("…[前 {from} 字节省略]"));
    }
    shown.push_str(&line[from..to]);
    if to < line.len() {
        shown.push_str(&format!("…[本行共 {} 字节，已截断]", line.len()));
    }
    shown
}

/// 从 i 向左归到最近的 UTF-8 字符边界
fn floor_char_boundary(s: &str, mut i: usize) -> usize {
    if i >= s.len() {
        return s.len();
    }
    while i > 0 && !s.is_char_boundary(i) {
        i -= 1;
    }
    i
}

/// 从 i 向右归到最近的 UTF-8 字符边界
fn ceil_char_boundary(s: &str, mut i: usize) -> usize {
    if i >= s.len() {
        return s.len();
    }
    while i < s.len() && !s.is_char_boundary(i) {
        i += 1;
    }
    i
}

/// 翻页指针：None = 已经取到末尾（returned 为 0 时必须给 None，否则模型会原地重试同一页）。
/// 参数：offset = 本次起始偏移；returned = 本次返回的命中数；truncated = 是否截断；timed_out = 是否超时。
pub fn next_offset_for(
    offset: usize,
    returned: usize,
    truncated: bool,
    timed_out: bool,
) -> Option<usize> {
    if returned == 0 {
        return None;
    }
    if truncated || timed_out {
        Some(offset + returned)
    } else {
        None
    }
}

/// 把命中拼成给模型的文本：首行统计头 + 逐条命中行。
/// 参数：out = 本次返回的命中；timed_out = 是否超时；next_offset = 续跑偏移；
///       elapsed_ms = 耗时毫秒；ignored = 参数没生效时的说明。
pub fn render_output(
    out: &[Hit],
    timed_out: bool,
    next_offset: Option<usize>,
    elapsed_ms: u128,
    ignored: &[String],
) -> String {
    let mut text = render_stats_header(out, elapsed_ms);
    append_paging_note(&mut text, timed_out, next_offset);
    append_param_notes(&mut text, ignored);
    append_hit_lines(&mut text, out);
    text
}

/// 首行统计头：匹配 N 处 / 文件 M 个 / 用时 T ms（+ 上下文行数 / 截断行数）。
/// 参数：out = 本次返回的命中；elapsed_ms = 耗时毫秒。
fn render_stats_header(out: &[Hit], elapsed_ms: u128) -> String {
    let files_hit: BTreeSet<&str> = out
        .iter()
        .filter(|h| !h.is_context)
        .map(|h| h.path.as_str())
        .collect();
    let matched = out.iter().filter(|h| !h.is_context).count();
    let ctx_lines = out.len() - matched;
    let clipped = out.iter().filter(|h| h.clipped).count();
    let mut text = format!(
        "匹配 {} 处 / 文件 {} 个 / 用时 {}ms",
        matched,
        files_hit.len(),
        elapsed_ms
    );
    if ctx_lines > 0 {
        text.push_str(&format!(" / 含 {} 行上下文", ctx_lines));
    }
    if clipped > 0 {
        text.push_str(&format!(
            " / {} 行超长已按 {} 字节截断",
            clipped, MAX_OUTPUT_COLUMNS
        ));
    }
    text
}

/// 追加续跑 / 超时说明（只在真发生时给可执行指令）。
/// 参数：text = 待追加文本；timed_out = 是否超时；next_offset = 续跑偏移。
fn append_paging_note(text: &mut String, timed_out: bool, next_offset: Option<usize>) {
    if let Some(next) = next_offset {
        if timed_out {
            text.push_str(&format!(" / 超时（用 offset={next} 继续）"));
        } else {
            text.push_str(&format!(" / 已截断（用 offset={next} 继续）"));
        }
    } else if timed_out {
        text.push_str(" / 超时（本次没取到结果，可原样重试或缩小 path）");
    }
}

/// 追加「参数没生效」的说明行（一条一行）。
/// 参数：text = 待追加文本；ignored = 说明列表。
fn append_param_notes(text: &mut String, ignored: &[String]) {
    for n in ignored {
        text.push('\n');
        text.push_str("[参数提示] ");
        text.push_str(n);
    }
}

/// 逐条追加命中行 path:line: text（上下文行用 - 分隔）。
/// 参数：text = 待追加文本；out = 本次返回的命中。
fn append_hit_lines(text: &mut String, out: &[Hit]) {
    for h in out {
        let sep = if h.is_context { '-' } else { ':' };
        text.push('\n');
        text.push_str(&h.path);
        text.push(sep);
        text.push_str(&h.line.to_string());
        text.push(sep);
        text.push(' ');
        text.push_str(&h.text);
    }
}
