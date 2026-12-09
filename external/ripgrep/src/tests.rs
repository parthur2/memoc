//! 检索引擎的单元测试：窗口合并 / glob / 编码判定 / 端到端检索。

use crate::output::next_offset_for;
use crate::search::window_keep;
use crate::support::detect::{is_utf8_like, looks_binary};
use crate::support::fsutil::glob_match;
use crate::support::policy::is_binary_name;
use crate::types::Hit;
use serde_json::json;
use std::fs;
use std::path::PathBuf;

/// 造一条命中（path / line / is_context 可控）。
fn hit(path: &str, line: usize, is_context: bool) -> Hit {
    Hit {
        path: path.to_string(),
        line,
        text: "x".to_string(),
        clipped: false,
        is_context,
    }
}

/// 在临时目录里写一组文件，返回该目录。
fn make_tree(name: &str) -> PathBuf {
    let base = std::env::temp_dir().join(format!("memoc_grep_test_{name}"));
    let _ = fs::remove_dir_all(&base);
    fs::create_dir_all(base.join("src")).unwrap();
    fs::write(
        base.join("src/main.rs"),
        "fn main() {\n    let needle = 1;\n    println!(\"needle\");\n}\n",
    )
    .unwrap();
    fs::write(base.join("src/util.rs"), "// no match here\n").unwrap();
    fs::write(base.join("README.md"), "needle in markdown\n").unwrap();
    base
}

#[test]
fn window_keep_keeps_only_the_window() {
    let hits = vec![hit("a", 1, false), hit("a", 2, false), hit("a", 3, false)];
    let w = window_keep(&hits, 0, 1, 1);
    assert_eq!(w.seen, 3);
    assert!(w.truncated);
    assert_eq!(w.keep, vec![false, true]);
}

#[test]
fn window_keep_reports_truncation_on_extra_hit() {
    let hits = vec![hit("a", 1, false), hit("a", 2, false), hit("a", 3, false)];
    let w = window_keep(&hits, 0, 0, 2);
    assert_eq!(w.seen, 3);
    assert!(w.truncated);
    assert_eq!(w.keep, vec![true, true]);
}

#[test]
fn window_keep_keeps_context_next_to_kept_hits() {
    let hits = vec![
        hit("a", 1, false),
        hit("a", 2, true),
        hit("a", 3, false),
        hit("a", 4, true),
    ];
    let w = window_keep(&hits, 0, 0, 2);
    assert_eq!(w.keep, vec![true, true, true, true]);
}

#[test]
fn window_keep_applies_offset_on_the_global_hit_sequence() {
    let hits = vec![hit("a", 1, false), hit("a", 2, false), hit("a", 3, false)];
    let w = window_keep(&hits, 1, 1, 1);
    assert_eq!(w.keep, vec![true]);
    assert!(w.truncated);
    assert_eq!(w.seen, 2);
}

#[test]
fn next_offset_is_none_when_nothing_returned() {
    assert_eq!(next_offset_for(0, 0, false, false), None);
    assert_eq!(next_offset_for(0, 0, true, true), None);
    assert_eq!(next_offset_for(0, 3, true, false), Some(3));
    assert_eq!(next_offset_for(5, 3, false, false), None);
}

#[test]
fn glob_match_supports_star_and_question() {
    assert!(glob_match("*.rs", "main.rs"));
    assert!(glob_match("*.rs", "src/deep/main.rs"));
    assert!(!glob_match("*.rs", "main.rsx"));
    assert!(glob_match("src/*.rs", "src/deep/main.rs"));
    assert!(glob_match("a?c", "abc"));
    assert!(!glob_match("a?c", "ac"));
}

#[test]
fn binary_extension_table_covers_common_types() {
    assert!(is_binary_name("a.png"));
    assert!(is_binary_name("A.EXE"));
    assert!(is_binary_name("x.db-wal"));
    assert!(!is_binary_name("x.rs"));
    assert!(!is_binary_name("Makefile"));
}

#[test]
fn utf8_like_accepts_damaged_and_truncated_input() {
    assert!(is_utf8_like("中文".as_bytes()));
    let mut damaged = vec![b'a'; 1000];
    damaged.push(0xFF);
    assert!(is_utf8_like(&damaged));
    let mut truncated = Vec::from("中".as_bytes());
    truncated.pop();
    assert!(is_utf8_like(&truncated));
    assert!(!is_utf8_like(&[0xCF, 0xB5, 0xCD, 0xB3, 0xB2, 0xE2, 0xCA, 0xD4]));
}

#[test]
fn looks_binary_detects_nul_bytes() {
    assert!(looks_binary(b"abc\x00def"));
    assert!(!looks_binary(b"plain text\n"));
}

#[test]
fn end_to_end_search_finds_hits_and_reports_stats() {
    let base = make_tree("e2e");
    let req = json!({ "pattern": "needle", "max_matches": 50 });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert!(out.contains("匹配 3 处"), "unexpected output: {out}");
    assert!(out.contains("文件 2 个"), "unexpected output: {out}");
    assert!(out.contains("src/main.rs:2:"), "unexpected output: {out}");
    assert!(out.contains("README.md:1:"), "unexpected output: {out}");
    assert_eq!(res["returned"].as_u64().unwrap(), 3);
    assert_eq!(res["scanned_files"].as_u64().unwrap(), 3);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn literal_search_does_not_treat_dots_as_regex() {
    let base = make_tree("literal");
    let req = json!({ "pattern": "n.edle", "literal": true });
    let res = crate::search_for_test(&base, &base, &req);
    assert_eq!(res["returned"].as_u64().unwrap(), 0);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn include_filter_narrows_candidates() {
    let base = make_tree("include");
    let req = json!({ "pattern": "needle", "include": "*.md" });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert!(out.contains("README.md"), "unexpected output: {out}");
    assert!(!out.contains("src/main.rs"), "unexpected output: {out}");
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn offset_pages_through_hits() {
    let base = make_tree("offset");
    let req = json!({ "pattern": "needle", "offset": 1, "max_matches": 1 });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert_eq!(res["returned"].as_u64().unwrap(), 1);
    assert!(out.contains("src/main.rs:2:"), "unexpected output: {out}");
    assert!(res["truncated"].as_bool().unwrap());
    assert_eq!(res["next_offset"].as_u64().unwrap(), 2);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn string_numeric_params_are_honored() {
    let base = make_tree("strnum");
    let req = json!({ "pattern": "needle", "max_matches": "1" });
    let res = crate::search_for_test(&base, &base, &req);
    assert_eq!(res["returned"].as_u64().unwrap(), 1);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn string_offset_pages_through_hits() {
    let base = make_tree("stroffset");
    let req = json!({ "pattern": "needle", "offset": "1", "max_matches": "1" });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert_eq!(res["returned"].as_u64().unwrap(), 1);
    assert!(out.contains("src/main.rs:2:"), "unexpected output: {out}");
    assert_eq!(res["next_offset"].as_u64().unwrap(), 2);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn clamped_numeric_param_is_reported() {
    let base = make_tree("clamp");
    let req = json!({ "pattern": "needle", "max_matches": 5000 });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert!(out.contains("参数提示"), "unexpected output: {out}");
    assert!(out.contains("max_matches=5000"), "unexpected output: {out}");
    assert!(out.contains("已按 1000 执行"), "unexpected output: {out}");
    assert_eq!(res["ignored_params"].as_array().unwrap().len(), 1);
    let _ = fs::remove_dir_all(&base);
}

#[test]
fn non_numeric_param_is_reported() {
    let base = make_tree("badnum");
    let req = json!({ "pattern": "needle", "max_matches": "abc" });
    let res = crate::search_for_test(&base, &base, &req);
    let out = res["output"].as_str().unwrap();
    assert!(out.contains("max_matches=abc"), "unexpected output: {out}");
    assert!(out.contains("不是数字"), "unexpected output: {out}");
    let _ = fs::remove_dir_all(&base);
}
