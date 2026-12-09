//! 命中类型、共享常量与扫描 Sink（结构拆分，逻辑不变）。

use crate::output::clip_columns;
use grep_regex::RegexMatcher;
use grep_searcher::{Searcher, SearcherBuilder, Sink, SinkContext, SinkFinish, SinkMatch};
use std::collections::BTreeSet;
use std::io;
use std::time::Instant;

/// 一次返回的匹配行数（默认 / 上限）
pub const DEFAULT_MAX_MATCHES: usize = 100;
pub const MAX_MAX_MATCHES: usize = 1000;

/// 单行输出的字节上限（等价 rg --max-columns，rg 默认 0 = 不限）
pub const MAX_OUTPUT_COLUMNS: usize = 400;

/// 目录扫描时的单文件体积上限（超过就不进候选）
pub const MAX_SCAN_FILE_BYTES: u64 = 2 * 1024 * 1024;

/// 单文件搜索时的体积上限（path 直指一个文件）
pub const MAX_SINGLE_FILE_BYTES: u64 = 64 * 1024 * 1024;

/// 二进制探测 / 编码探测的取样长度（一次读取供两道闸共用）
pub const SNIFF_BYTES: usize = 64 * 1024;

/// 上下文行的条数上限（grep -C 的 N）
pub const MAX_CONTEXT: usize = 10;

/// 软超时：到点就带着已找到的结果返回
pub const DEFAULT_TIMEOUT_MS: u128 = 20_000;

/// 工作线程数上限（防止在超大核数机器上开一堆线程抢 I/O）
pub const MAX_WORKERS: usize = 16;

/// 一行命中（或一行上下文）
///
/// path 是相对搜索根的路径，line 是 1-based 行号，text 已去掉行尾终止符并过了列宽闸。
#[derive(Debug, Clone)]
pub struct Hit {
    pub path: String,
    pub line: usize,
    pub text: String,
    /// text 是否被列宽闸裁过窗口
    pub clipped: bool,
    /// 这一行是上下文行（context 参数带出来的邻居），不是命中行
    pub is_context: bool,
}

/// 已解析、已夹取的检索参数（只读共享给工作线程）
pub struct Query {
    pub matcher: RegexMatcher,
    /// 每文件 clone 一份再按需设 encoding —— SearcherBuilder: Clone
    pub builder: SearcherBuilder,
    pub offset: usize,
    pub max_matches: usize,
    /// 命中行前后各取几行（0 = 不要上下文行）
    pub context: usize,
    /// 只在这个行号之后找（1-based，含该行）；0 = 不过滤
    pub start_line: usize,
    /// 已降成小写的 glob 列表（空 = 不过滤）
    pub include: Vec<String>,
    /// 是否过滤 .gitignore 命中的内容与二进制文件（true = 过滤；false = 连这些一起搜）
    pub filter_ignored: bool,
    /// 额外排除的路径或文件（相对搜索根的路径 / glob）
    pub exclude: Vec<String>,
    /// 参数没生效时的说明（数值被夹取 / 认不出 / 类型不对）—— 引擎写进回执，让模型看得见
    pub ignored: Vec<String>,
}

/// 跨文件的累计统计（与命中本身分开，命中按序合并时才落地）
#[derive(Default)]
pub struct Stats {
    pub scanned_files: usize,
    pub skipped_binary: usize,
    pub skipped_large: usize,
    pub unreadable: usize,
    /// 源文件解码时出现过的编码（去重）
    pub source_encodings: BTreeSet<String>,
    pub truncated: bool,
    pub timed_out: bool,
}

/// 单个文件的检索结果（并行执行时自带全部统计，再由调用方按文件序合并）
#[derive(Default)]
pub struct FileHits {
    /// 命中行与其上下文行（按行号升序）
    pub hits: Vec<Hit>,
    /// 本文件内见过的命中数（含被窗口跳过的）—— offset 分页的基准
    pub seen: usize,
    /// 本文件内命中数已超过全局窗口末端
    pub truncated: bool,
    pub timed_out: bool,
    pub skipped_binary: bool,
    pub skipped_large: bool,
    pub unreadable: bool,
    /// 是否真的读盘并匹配过（被闸掉的另计）
    pub scanned: bool,
    /// 该文件被当成什么编码搜的
    pub encoding: Option<String>,
}

/// 收集命中的 Sink：条数闸与超时闸都在这里（命中回调是唯一能逐行感知进度的地方）
pub struct HitSink<'a> {
    /// 只为给超长行定位命中位置（不参与哪一行算命中的判定）
    pub matcher: &'a RegexMatcher,
    /// 命中行 + 上下文行（按行号升序）；path 由合并阶段填
    pub hits: Vec<Hit>,
    /// 本文件内已见命中数（含被窗口跳过的）—— 只数命中行
    pub seen: usize,
    /// 本文件最多收集多少条 = 全局窗口末端 + 1（多出的一条只说明后面还有）
    pub cap: usize,
    /// 上下文行数上限
    pub context: usize,
    /// 低于这个行号的命中既不收也不计数
    pub start_line: usize,
    pub deadline: Instant,
    pub truncated: bool,
    pub timed_out: bool,
    /// 扫描途中撞上 NUL（前置 64KB 探测漏网）⇒ 该文件命中已残缺
    pub binary_quit: bool,
}

impl Sink for HitSink<'_> {
    type Error = io::Error;

    /// 每轮开始检查超时；到点就停并标记 timed_out。
    fn begin(&mut self, _searcher: &Searcher) -> Result<bool, Self::Error> {
        if Instant::now() >= self.deadline {
            self.timed_out = true;
            return Ok(false);
        }
        Ok(true)
    }

    /// 收命中行：过行号闸、条数闸、列宽闸，逐行推进行号。
    fn matched(&mut self, _searcher: &Searcher, mat: &SinkMatch<'_>) -> Result<bool, Self::Error> {
        if Instant::now() >= self.deadline {
            self.timed_out = true;
            return Ok(false);
        }
        let mut line_no = mat.line_number().unwrap_or(0) as usize;
        for raw in mat.lines() {
            if self.start_line > 0 && line_no > 0 && line_no < self.start_line {
                line_no += 1;
                continue;
            }
            self.seen += 1;
            if self.seen > self.cap {
                self.truncated = true;
                return Ok(false);
            }
            let line = String::from_utf8_lossy(strip_eol(raw));
            let clipped = line.len() > MAX_OUTPUT_COLUMNS;
            let text = if clipped {
                clip_columns(&line, self.matcher, MAX_OUTPUT_COLUMNS)
            } else {
                line.into_owned()
            };
            self.hits.push(Hit {
                path: String::new(),
                line: line_no,
                text,
                clipped,
                is_context: false,
            });
            line_no += 1;
        }
        Ok(true)
    }

    /// 收上下文行：不计入 seen、受条数预算约束、与命中行共用列宽闸。
    fn context(&mut self, _searcher: &Searcher, ctx: &SinkContext<'_>) -> Result<bool, Self::Error> {
        if Instant::now() >= self.deadline {
            self.timed_out = true;
            return Ok(false);
        }
        let budget = self.cap.saturating_mul(2 * self.context + 1) + 16;
        if self.hits.len() >= budget {
            self.truncated = true;
            return Ok(false);
        }
        let mut line_no = ctx.line_number().unwrap_or(0) as usize;
        for raw in ctx.bytes().split(|b| *b == b'\n') {
            let this_no = line_no;
            line_no += 1;
            if raw.is_empty() {
                continue;
            }
            if self.start_line > 0 && this_no > 0 && this_no < self.start_line {
                continue;
            }
            let line = String::from_utf8_lossy(strip_eol(raw));
            let clipped = line.len() > MAX_OUTPUT_COLUMNS;
            let text = if clipped {
                clip_columns(&line, self.matcher, MAX_OUTPUT_COLUMNS)
            } else {
                line.into_owned()
            };
            self.hits.push(Hit {
                path: String::new(),
                line: this_no,
                text,
                clipped,
                is_context: true,
            });
        }
        Ok(true)
    }

    /// 扫描收尾：binary_byte_offset 有值说明途中撞上 NUL，该文件命中已残缺。
    fn finish(&mut self, _searcher: &Searcher, f: &SinkFinish) -> Result<(), Self::Error> {
        if f.binary_byte_offset().is_some() {
            self.binary_quit = true;
        }
        Ok(())
    }
}

/// 去掉行尾终止符：先吃 \n，只在吃掉了 \n 之后才吃紧跟的 \r。
/// 参数：bytes = 含终止符的行字节。
pub fn strip_eol(mut bytes: &[u8]) -> &[u8] {
    if bytes.last() == Some(&b'\n') {
        bytes = &bytes[..bytes.len() - 1];
        if bytes.last() == Some(&b'\r') {
            bytes = &bytes[..bytes.len() - 1];
        }
    }
    bytes
}
