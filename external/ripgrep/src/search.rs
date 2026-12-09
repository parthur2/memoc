//! 单文件扫描、窗口判定与并行遍历（结构拆分，逻辑不变）。

use crate::query::{detect_line_terminator, exclude_hit, include_hit, pick_encoding, read_prefix};
use crate::support::fsutil::{collect_files, relative_hit_path};
use crate::support::policy::is_binary_name;
use crate::types::{
    FileHits, Hit, HitSink, Query, Stats, MAX_SCAN_FILE_BYTES, MAX_SINGLE_FILE_BYTES,
    MAX_WORKERS, SNIFF_BYTES,
};
use std::fs::File;
use std::io::{Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Barrier, Mutex};
use std::time::Instant;

/// 扫描单个文件：过扩展名闸 / 体积闸 / 内容二进制闸，再做真正的匹配。
/// 参数：path = 文件；query = 检索参数；deadline = 软超时；max_bytes = 体积上限；skip_by_extension = 是否套扩展名闸。
pub fn search_one(
    path: &Path,
    query: &Query,
    deadline: Instant,
    max_bytes: u64,
    skip_by_extension: bool,
) -> FileHits {
    let mut r = FileHits::default();
    if !extension_and_size_ok(path, &mut r, max_bytes, skip_by_extension && query.filter_ignored) {
        return r;
    }
    let Some((file, prefix)) = open_binary_checked(path, &mut r, query.filter_ignored) else {
        return r;
    };

    let (label, encoding) = pick_encoding(&prefix);
    let mut builder = query.builder.clone();
    builder.line_terminator(detect_line_terminator(&prefix));
    if let Some(enc) = encoding {
        builder.encoding(Some(enc));
    }
    let mut searcher = builder.build();

    let mut sink = new_hit_sink(query, deadline);
    match searcher.search_file(&query.matcher, &file, &mut sink) {
        Ok(()) => {
            if sink.binary_quit {
                r.skipped_binary = true;
                return r;
            }
            r.hits = sink.hits;
            r.seen = sink.seen;
            r.truncated = sink.truncated;
            r.timed_out = sink.timed_out;
            r.encoding = Some(label);
            r.scanned = true;
        }
        Err(_) => r.unreadable = true,
    }
    r
}

/// 闸 2/3：扩展名与体积 —— 拦下时返回 false（r 已带上对应标记）。
/// 参数：path = 文件；r = 结果累加器；max_bytes = 体积上限；skip_by_extension = 是否套扩展名闸。
fn extension_and_size_ok(
    path: &Path,
    r: &mut FileHits,
    max_bytes: u64,
    skip_by_extension: bool,
) -> bool {
    if skip_by_extension {
        let name = path
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        if is_binary_name(&name) {
            r.skipped_binary = true;
            return false;
        }
    }
    let len = match std::fs::metadata(path) {
        Ok(m) => m.len(),
        Err(_) => {
            r.unreadable = true;
            return false;
        }
    };
    if len > max_bytes {
        r.skipped_large = true;
        return false;
    }
    true
}

/// 闸 4 + 前缀探测 + 回绕：返回 (文件, 前缀字节)；拦下时 None。
/// 参数：path = 文件；r = 结果累加器；filter_ignored = 是否套二进制内容闸。
fn open_binary_checked(path: &Path, r: &mut FileHits, filter_ignored: bool) -> Option<(File, Vec<u8>)> {
    let mut file = match File::open(path) {
        Ok(f) => f,
        Err(_) => {
            r.unreadable = true;
            return None;
        }
    };
    let prefix = match read_prefix(&mut file, SNIFF_BYTES) {
        Ok(b) => b,
        Err(_) => {
            r.unreadable = true;
            return None;
        }
    };
    if filter_ignored && crate::support::detect::looks_binary(&prefix) {
        r.skipped_binary = true;
        return None;
    }
    if file.seek(SeekFrom::Start(0)).is_err() {
        r.unreadable = true;
        return None;
    }
    Some((file, prefix))
}

/// 造一个一次文件扫描的命中收集器。
/// 参数：query = 检索参数；deadline = 软超时。
fn new_hit_sink(query: &Query, deadline: Instant) -> HitSink<'_> {
    HitSink {
        matcher: &query.matcher,
        hits: Vec::new(),
        seen: 0,
        cap: query.offset + query.max_matches + 1,
        context: query.context,
        start_line: query.start_line,
        deadline,
        truncated: false,
        timed_out: false,
        binary_quit: false,
    }
}

/// 一批命中的窗口保留判定结果
pub struct WindowKeep {
    /// 与传入的 hits 一一对应：true = 这一行进输出
    pub keep: Vec<bool>,
    /// 本批里计入 seen 的命中数（含窗口之前的、含触发截断的那一条）
    pub seen: usize,
    /// 窗口之外还有命中没进来
    pub truncated: bool,
}

/// 把一批命中收进全局窗口 (offset, offset+max_matches]（窗口只有这一处实现）。
/// 参数：hits = 单文件命中；base = 本文件之前已见的全局命中数；offset = 全局起始偏移；max_matches = 窗口长度。
pub fn window_keep(hits: &[Hit], base: usize, offset: usize, max_matches: usize) -> WindowKeep {
    let window_end = offset + max_matches;
    let mut flags: Vec<Option<bool>> = Vec::with_capacity(hits.len());
    let mut seen = 0usize;
    let mut truncated = false;
    let mut stop_at = hits.len();
    for (i, hit) in hits.iter().enumerate() {
        if hit.is_context {
            flags.push(None);
            continue;
        }
        seen += 1;
        let global_no = base + seen;
        if global_no > window_end {
            stop_at = i;
            truncated = true;
            break;
        }
        flags.push(Some(global_no > offset));
    }
    flags.truncate(stop_at);

    let prev_keep = keep_from_previous(&flags);
    let next_keep = keep_from_next(&flags);

    let keep = flags
        .iter()
        .enumerate()
        .map(|(i, f)| match f {
            Some(k) => *k,
            None => prev_keep[i].unwrap_or(false) || next_keep[i].unwrap_or(false),
        })
        .collect();

    WindowKeep {
        keep,
        seen,
        truncated,
    }
}

/// 上下文行跟随上一条命中（正序扫描）
fn keep_from_previous(flags: &[Option<bool>]) -> Vec<Option<bool>> {
    let mut out = vec![None; flags.len()];
    let mut last = None;
    for (i, f) in flags.iter().enumerate() {
        if let Some(k) = f {
            last = Some(*k);
        }
        out[i] = last;
    }
    out
}

/// 上下文行跟随下一条命中（逆序扫描）
fn keep_from_next(flags: &[Option<bool>]) -> Vec<Option<bool>> {
    let mut out = vec![None; flags.len()];
    let mut last = None;
    for (i, f) in flags.iter().enumerate().rev() {
        if let Some(k) = f {
            last = Some(*k);
        }
        out[i] = last;
    }
    out
}

/// 把一个文件的结果按序并入全局窗口（base = 本文件之前的全局命中数，窗口按全局序号判定）。
/// 参数：root = 相对展示基准；path = 文件全路径；r = 该文件结果；offset = 全局起始偏移；max_matches = 窗口长度；out/seen/stats = 累加器。
#[allow(clippy::too_many_arguments)]
fn merge_one(
    root: &Path,
    path: &Path,
    r: FileHits,
    offset: usize,
    max_matches: usize,
    out: &mut Vec<Hit>,
    seen: &mut usize,
    stats: &mut Stats,
) {
    if r.skipped_binary {
        stats.skipped_binary += 1;
    }
    if r.skipped_large {
        stats.skipped_large += 1;
    }
    if r.unreadable {
        stats.unreadable += 1;
    }
    if r.scanned {
        stats.scanned_files += 1;
    }
    if let Some(e) = r.encoding {
        stats.source_encodings.insert(e);
    }
    if r.timed_out {
        stats.timed_out = true;
    }

    let path_str = relative_hit_path(root, path);

    let w = window_keep(&r.hits, *seen, offset, max_matches);
    *seen += w.seen;
    if w.truncated {
        stats.truncated = true;
    }

    for (i, mut hit) in r.hits.into_iter().take(w.keep.len()).enumerate() {
        if w.keep[i] {
            hit.path = path_str.clone();
            out.push(hit);
        }
    }
    if r.truncated {
        stats.truncated = true;
    }
}

/// 遍历搜索根并逐个文件扫描（固定线程池 + 轮次屏障，保证合并顺序恒等于文件全序）。
/// 参数：root = 搜索根；display_root = 命中路径的相对基准；query = 检索参数；deadline = 软超时。
pub fn run_search(
    root: &Path,
    display_root: &Path,
    query: &Query,
    deadline: Instant,
) -> (Vec<Hit>, Stats) {
    let max_matches = query.max_matches;
    let mut stats = Stats::default();
    let mut out: Vec<Hit> = Vec::new();
    let mut seen = 0usize;

    if root.is_file() {
        let r = search_one(root, query, deadline, MAX_SINGLE_FILE_BYTES, false);
        merge_one(
            display_root,
            root,
            r,
            query.offset,
            max_matches,
            &mut out,
            &mut seen,
            &mut stats,
        );
        return (out, stats);
    }

    let files = included_files(root, display_root, query);
    if files.is_empty() {
        return (out, stats);
    }

    let mut state = MergeState {
        out: &mut out,
        seen: &mut seen,
        stats: &mut stats,
        max_matches,
    };
    scan_files_in_parallel(root, query, deadline, &files, &mut state);
    (out, stats)
}

/// include 预过滤：落在收集之后、进线程池之前（被过滤的文件不计入任何计数）。
/// 参数：root = 搜索根；display_root = 相对基准；query = 检索参数。
fn included_files(root: &Path, display_root: &Path, query: &Query) -> Vec<PathBuf> {
    collect_files(root, query.filter_ignored)
        .into_iter()
        .filter(|p| include_hit(&query.include, display_root, p))
        .filter(|p| !exclude_hit(&query.exclude, display_root, p))
        .collect()
}

/// 并行扫描的合并现场：命中累积、offset 基准与全局统计
struct MergeState<'a> {
    out: &'a mut Vec<Hit>,
    seen: &'a mut usize,
    stats: &'a mut Stats,
    /// 全局窗口长度（offset + max_matches 是窗口末端）
    max_matches: usize,
}

/// 固定线程池 + 轮次屏障并行扫描，主线程按下标升序逐轮合并。
/// 参数：root = 相对基准；query = 检索参数；deadline = 软超时；files = 候选文件（已排序）；state = 合并现场。
fn scan_files_in_parallel(
    root: &Path,
    query: &Query,
    deadline: Instant,
    files: &[PathBuf],
    state: &mut MergeState<'_>,
) {
    let workers = std::thread::available_parallelism()
        .map(|n| n.get())
        .unwrap_or(4)
        .clamp(1, MAX_WORKERS)
        .min(files.len());
    let rounds = files.len().div_ceil(workers);

    let slots: Mutex<Vec<Option<FileHits>>> = Mutex::new((0..files.len()).map(|_| None).collect());
    let stop = AtomicBool::new(false);
    let barrier = Barrier::new(workers + 1);

    std::thread::scope(|scope| {
        let files_ref = files;
        let slots_ref = &slots;
        let stop_ref = &stop;
        let barrier_ref = &barrier;
        for w in 0..workers {
            scope.spawn(move || {
                for r in 0..rounds {
                    let idx = r * workers + w;
                    if idx < files_ref.len() && !stop_ref.load(Ordering::Relaxed) {
                        scan_into_slot(idx, files_ref, query, deadline, slots_ref);
                    }
                    barrier_ref.wait();
                }
            });
        }

        for r in 0..rounds {
            barrier.wait();
            if stop.load(Ordering::Relaxed) {
                continue;
            }
            merge_round(r, workers, files, &slots, root, query, state, &stop);
        }
    });
}

/// 工作线程的一轮：扫描第 idx 个文件并把结果放进槽位（panic 必须兜住，否则线程会卡在屏障上）。
/// 参数：idx = 文件下标；files = 候选文件；query = 检索参数；deadline = 软超时；slots = 槽位容器。
fn scan_into_slot(
    idx: usize,
    files: &[PathBuf],
    query: &Query,
    deadline: Instant,
    slots: &Mutex<Vec<Option<FileHits>>>,
) {
    let one = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        search_one(&files[idx], query, deadline, MAX_SCAN_FILE_BYTES, true)
    }))
    .unwrap_or_else(|_| FileHits {
        unreadable: true,
        ..FileHits::default()
    });
    slots.lock().unwrap()[idx] = Some(one);
}

/// 主线程合并一轮：按下标升序取走槽位并并入全局结果。
/// 参数：r = 轮次；workers = 线程数；files = 候选文件；slots = 槽位容器；root = 相对基准；query = 检索参数；state = 合并现场；stop = 停止标志。
#[allow(clippy::too_many_arguments)]
fn merge_round(
    r: usize,
    workers: usize,
    files: &[PathBuf],
    slots: &Mutex<Vec<Option<FileHits>>>,
    root: &Path,
    query: &Query,
    state: &mut MergeState<'_>,
    stop: &AtomicBool,
) {
    let lo = r * workers;
    let hi = (lo + workers).min(files.len());
    let ready: Vec<(usize, FileHits)> = {
        let mut guard = slots.lock().unwrap();
        (lo..hi)
            .filter_map(|idx| guard[idx].take().map(|one| (idx, one)))
            .collect()
    };
    for (idx, one) in ready {
        merge_one(
            root,
            &files[idx],
            one,
            query.offset,
            state.max_matches,
            state.out,
            state.seen,
            state.stats,
        );
        if state.stats.truncated || state.stats.timed_out {
            stop.store(true, Ordering::Relaxed);
            break;
        }
    }
}
