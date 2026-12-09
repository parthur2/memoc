//! 目录遍历 / glob 匹配 / 相对路径展示（移植自 memochat builtin.file_ext）。

use std::path::{Path, PathBuf};

/// 目录遍历深度上限，避免在超大仓库里失控
pub const MAX_DEPTH: usize = 20;

/// 遍历时跳过的噪声目录（只认目录，不吞同名的普通文件）
pub const SKIP_DIRS: &[&str] = &[
    ".git",
    "node_modules",
    "target",
    "dist",
    "build",
    "__pycache__",
    ".venv",
    "venv",
    ".workbuddy",
];

/// 简易 glob 匹配：只支持 `*` 与 `?`，`*` 会跨过路径分隔符。
/// 参数：pattern = glob 模式；text = 待匹配串（整体匹配）。
pub fn glob_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern.chars().collect();
    let t: Vec<char> = text.chars().collect();
    glob_rec(&p, 0, &t, 0)
}

/// glob 递归匹配：p/pi = 模式与游标；t/ti = 文本与游标。
fn glob_rec(p: &[char], mut pi: usize, t: &[char], mut ti: usize) -> bool {
    while pi < p.len() {
        match p[pi] {
            '*' => {
                while pi + 1 < p.len() && p[pi + 1] == '*' {
                    pi += 1;
                }
                if pi + 1 == p.len() {
                    return true;
                }
                for k in ti..=t.len() {
                    if glob_rec(p, pi + 1, t, k) {
                        return true;
                    }
                }
                return false;
            }
            '?' => {
                if ti >= t.len() {
                    return false;
                }
                pi += 1;
                ti += 1;
            }
            c => {
                if ti >= t.len() || t[ti] != c {
                    return false;
                }
                pi += 1;
                ti += 1;
            }
        }
    }
    ti == t.len()
}

/// 递归收集目录下的文件（跳过噪声目录与 .gitignore 命中的项），按全路径排序。
/// 参数：root = 搜索根目录；filter_ignored = 是否套用 .gitignore（false = 连被忽略的内容一起收）。
pub fn collect_files(root: &Path, filter_ignored: bool) -> Vec<PathBuf> {
    let walker = ignore::WalkBuilder::new(root)
        .max_depth(Some(MAX_DEPTH))
        .hidden(false)
        .parents(false)
        .git_ignore(filter_ignored)
        .git_exclude(filter_ignored)
        .git_global(false)
        .follow_links(false)
        .filter_entry(|entry| {
            if entry.depth() == 0 {
                return true;
            }
            if !entry.file_type().map(|t| t.is_dir()).unwrap_or(false) {
                return true;
            }
            entry
                .file_name()
                .to_str()
                .map(|n| !SKIP_DIRS.contains(&n))
                .unwrap_or(true)
        })
        .build();

    let mut files: Vec<PathBuf> = Vec::new();
    for entry in walker.flatten() {
        if entry.file_type().map(|t| t.is_file()).unwrap_or(false) {
            files.push(entry.into_path());
        }
    }
    files.sort_by_cached_key(|p| p.to_string_lossy().to_lowercase());
    files
}

/// 给模型看的路径：相对 root + 正斜杠（退化为文件名时用裸文件名）。
/// 参数：root = 相对基准目录；path = 命中文件全路径。
pub fn relative_hit_path(root: &Path, path: &Path) -> String {
    let rel = path
        .strip_prefix(root)
        .unwrap_or(path)
        .to_string_lossy()
        .replace('\\', "/");
    if rel.is_empty() {
        path.file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default()
    } else {
        rel
    }
}
