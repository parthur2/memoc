//! 编码判定（容忍局部损坏的 UTF-8）与字节级二进制粗判（移植自 memochat builtin.encoding.detect）。

/// 这段字节是否全是合法 UTF-8 —— 允许末尾停在多字节字符中间（取样固有性质）。
fn is_utf8_ignoring_truncated_tail(bytes: &[u8]) -> bool {
    match std::str::from_utf8(bytes) {
        Ok(_) => true,
        Err(e) => e.error_len().is_none(),
    }
}

/// 这段字节是否「像 UTF-8」：合法 UTF-8 / 尾部被截断 / 局部损坏都算。
/// 参数：raw = 待判定的字节切片。
pub fn is_utf8_like(raw: &[u8]) -> bool {
    if is_utf8_ignoring_truncated_tail(raw) {
        return true;
    }
    if count_valid_high_bytes(raw) * 2 > count_high_bytes(raw) {
        return true;
    }
    count_invalid_bytes(raw) * 20 < raw.len()
}

/// ≥ 0x80 的字节总数
fn count_high_bytes(raw: &[u8]) -> usize {
    raw.iter().filter(|b| **b >= 0x80).count()
}

/// 落在合法 UTF-8 段里的 ≥ 0x80 字节数（尾部被截断的那段也算合法）
fn count_valid_high_bytes(raw: &[u8]) -> usize {
    let mut valid_high = 0usize;
    let mut rest = raw;
    loop {
        match std::str::from_utf8(rest) {
            Ok(text) => return valid_high + count_high_bytes(text.as_bytes()),
            Err(e) => {
                let valid = e.valid_up_to();
                valid_high += count_high_bytes(&rest[..valid]);
                let Some(skip) = e.error_len() else {
                    return valid_high;
                };
                let next = valid + skip;
                if next >= rest.len() {
                    return valid_high;
                }
                rest = &rest[next..];
            }
        }
    }
}

/// 真正非法的字节数（尾部被截断的那种不算）
fn count_invalid_bytes(raw: &[u8]) -> usize {
    let mut invalid = 0usize;
    let mut rest = raw;
    loop {
        match std::str::from_utf8(rest) {
            Ok(_) => return invalid,
            Err(e) => {
                let valid = e.valid_up_to();
                let Some(skip) = e.error_len() else {
                    return invalid;
                };
                invalid += skip;
                let next = valid + skip;
                if next >= rest.len() {
                    return invalid;
                }
                rest = &rest[next..];
            }
        }
    }
}

/// 粗判是否二进制：含 NUL 字节，或不可打印字节占比过高。
/// 参数：raw = 文件前缀字节（调用方只取前 64KB）。
pub fn looks_binary(raw: &[u8]) -> bool {
    if raw.is_empty() {
        return false;
    }
    if raw.contains(&0) {
        return true;
    }
    let sample = &raw[..raw.len().min(4096)];
    let weird = sample
        .iter()
        .filter(|b| **b < 0x09 || (**b > 0x0d && **b < 0x20))
        .count();
    weird * 100 / sample.len().max(1) > 5
}
