//! 二进制扩展名表（移植自 memochat builtin.line_ending.policy，全仓唯一一份）。

/// 常见二进制扩展名：命中即不做内容检索
pub const BINARY_EXTENSIONS: &[&str] = &[
    "exe", "dll", "so", "dylib", "pdb", "lib", "a", "o", "obj", "rlib", "rmeta", "bin", "class",
    "png", "jpg", "jpeg", "gif", "webp", "ico", "icns", "bmp", "tiff", "tif",
    "pdf", "zip", "gz", "tgz", "7z", "rar", "tar", "jar", "war",
    "woff", "woff2", "ttf", "otf", "eot",
    "db", "db-shm", "db-wal", "db-journal", "sqlite", "sqlite3",
    "mp3", "mp4", "wav", "avi", "mov", "mkv", "webm", "flac", "ogg",
    "wasm", "pyc", "pyd", "iso", "dmg", "msi", "cab",
];

/// 取文件名的小写扩展名（无扩展名 / 隐藏文件返回 None）。
/// 参数：name = 文件名（不含目录）。
fn extension_of(name: &str) -> Option<String> {
    let (stem, ext) = name.rsplit_once('.')?;
    if stem.is_empty() || ext.is_empty() {
        return None;
    }
    Some(ext.to_ascii_lowercase())
}

/// 按文件名判定是否二进制（目录扫描时的扩展名闸）。
/// 参数：name = 文件名（不含目录）。
pub fn is_binary_name(name: &str) -> bool {
    let lowered = name.to_ascii_lowercase();
    extension_of(&lowered)
        .map(|ext| BINARY_EXTENSIONS.contains(&ext.as_str()))
        .unwrap_or(false)
}
