//! memoc_grep —— ripgrep 库版内容检索引擎，以 C ABI 暴露给 memoc 的内置 grep 工具。
//! 实现移植自 memochat 的 builtin.grep.search，对外只留 memoc_grep_search 一个入口。

mod output;
mod query;
mod search;
mod support;
mod types;

#[cfg(test)]
mod tests;

use output::{next_offset_for, render_output};
use query::build_query;
use search::run_search;
use serde_json::{json, Value};
use std::ffi::{c_char, CStr, CString};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};
use types::DEFAULT_TIMEOUT_MS;

/// C ABI 入口：请求 JSON 进、响应 JSON 出（堆分配字符串，调用方用 memoc_grep_free 释放）。
/// 参数：req_json = UTF-8 请求 JSON；out_json = 出参（接收堆分配字符串指针）。
/// 返回：0 = 成功；非 0 = 失败（失败原因写在响应 JSON 的 "error" 字段里）。
#[no_mangle]
pub unsafe extern "C" fn memoc_grep_search(req_json: *const c_char, out_json: *mut *mut c_char) -> i32 {
    if out_json.is_null() {
        return -1;
    }
    *out_json = std::ptr::null_mut();
    let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let raw = if req_json.is_null() {
            ""
        } else {
            CStr::from_ptr(req_json).to_str().unwrap_or("")
        };
        match serde_json::from_str::<Value>(raw) {
            Ok(req) => run_request(&req),
            Err(e) => error_response(&format!("[bad_request] 请求 JSON 解析失败：{e}")),
        }
    }));
    let resp = match outcome {
        Ok(r) => r,
        Err(_) => error_response("[internal_error] 检索引擎内部异常（panic 已捕获）"),
    };
    let text = match CString::new(resp) {
        Ok(c) => c,
        Err(_) => return -1,
    };
    *out_json = text.into_raw();
    0
}

/// 释放 memoc_grep_search 返回的字符串。
/// 参数：ptr = 之前拿到的响应字符串指针（可传 null）。
#[no_mangle]
pub unsafe extern "C" fn memoc_grep_free(ptr: *mut c_char) {
    if !ptr.is_null() {
        drop(CString::from_raw(ptr));
    }
}

/// 引擎版本号（C ABI 自检用：调用方可确认加载到的就是预期的库）。
#[no_mangle]
pub unsafe extern "C" fn memoc_grep_version() -> *const c_char {
    concat!("memoc_grep ", env!("CARGO_PKG_VERSION"), "\0").as_ptr() as *const c_char
}

/// 跑一次检索并组装响应 JSON。
/// 参数：req = 请求 JSON。
fn run_request(req: &Value) -> String {
    let root = req.get("root").and_then(|v| v.as_str()).unwrap_or("");
    if root.is_empty() {
        return error_response("[missing_param] Missing 'root' parameter：缺少搜索根目录。");
    }
    let root_path = PathBuf::from(root);
    if !root_path.exists() {
        return error_response(&format!("[file_not_found] 搜索路径不存在：'{root}'。"));
    }
    let display_root = match req.get("display_root").and_then(|v| v.as_str()) {
        Some(s) if !s.is_empty() => PathBuf::from(s),
        _ => root_path.clone(),
    };

    let started = Instant::now();
    let query = match build_query(req) {
        Ok(q) => q,
        Err(e) => return error_response(&e),
    };
    let deadline = started + Duration::from_millis(DEFAULT_TIMEOUT_MS as u64);
    let (out, stats) = run_search(&root_path, &display_root, &query, deadline);
    let elapsed_ms = started.elapsed().as_millis();

    let returned = out.iter().filter(|h| !h.is_context).count();
    let next_offset = next_offset_for(query.offset, returned, stats.truncated, stats.timed_out);
    let body = render_output(&out, stats.timed_out, next_offset, elapsed_ms, &query.ignored);

    let resp = json!({
        "ok": true,
        "error": "",
        "output": body,
        "path": root,
        "returned": returned,
        "offset": query.offset,
        "next_offset": next_offset,
        "truncated": stats.truncated,
        "timed_out": stats.timed_out,
        "scanned_files": stats.scanned_files,
        "skipped_binary": stats.skipped_binary,
        "skipped_large": stats.skipped_large,
        "unreadable": stats.unreadable,
        "source_encodings": stats.source_encodings.iter().collect::<Vec<_>>(),
        "ignored_params": query.ignored,
    });
    resp.to_string()
}

/// 造一个失败响应（ok=false + 错误原因）。
/// 参数：message = 错误原因（带 [marker] 前缀）。
fn error_response(message: &str) -> String {
    json!({ "ok": false, "error": message }).to_string()
}

/// 供单元测试直接调用的检索入口（不经 C ABI）。
/// 参数：root = 搜索根；display_root = 相对基准；req = 其余检索参数。
pub fn search_for_test(root: &Path, display_root: &Path, req: &Value) -> Value {
    let started = Instant::now();
    let query = build_query(req).expect("query");
    let deadline = started + Duration::from_millis(DEFAULT_TIMEOUT_MS as u64);
    let (out, stats) = run_search(root, display_root, &query, deadline);
    let returned = out.iter().filter(|h| !h.is_context).count();
    let next_offset = next_offset_for(query.offset, returned, stats.truncated, stats.timed_out);
    json!({
        "output": render_output(&out, stats.timed_out, next_offset, started.elapsed().as_millis(), &query.ignored),
        "returned": returned,
        "next_offset": next_offset,
        "truncated": stats.truncated,
        "timed_out": stats.timed_out,
        "scanned_files": stats.scanned_files,
        "skipped_binary": stats.skipped_binary,
        "skipped_large": stats.skipped_large,
        "unreadable": stats.unreadable,
        "source_encodings": stats.source_encodings.iter().collect::<Vec<_>>(),
        "ignored_params": query.ignored,
    })
}
