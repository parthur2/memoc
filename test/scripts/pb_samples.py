# -*- coding: utf-8 -*-
"""pb_samples.py —— 「项目浏览」真机测试的**样本文件**（名字 + 内容 + 自造 PNG）。

🔴 为什么抽出来：verify_projbrowser.py 加完 v1.34.0 的场景后超过 **30KB 上限**
   （AGENTS.md 硬规则，test/scripts/scan_30kb.py 会报红）⇒ 样本清单单独成文件。

🔴 造样本必须**自身合法**，否则会误判成「产品坏了」：
   · PNG 要带 chunk 的 CRC（漏了 ⇒ 浏览器拒载 ⇒ 误判「图片加载失败」）；
   · 坏 SVG / 坏 mermaid 是**故意**坏的（那是本测试要验的缺陷），
     但坏法要**唯一且明确**（裸 `&` / 标签里的方括号），别写成半截文件。
"""
import struct
import zlib

# ---------------------------------------------------------------- 文件名
CODE_NAME = "hello.cpp"
MD_NAME = "README.md"
IMG_NAME = "logo.png"
DIR_NAME = "src"
SUB_NAME = "main.py"
TXT_NAME = "notes.txt"          # 纯文本（扩展名不在任何白名单里）
BIN_NAME = "blob.bin"            # 二进制（含 NUL）
BAD_SVG_NAME = "broken_svg.svg"  # **不是合法 XML** 的 SVG（正文里有裸 &）
BAD_MD_NAME = "bad_mermaid.md"   # mermaid 标签里有 #[path]（方括号）⇒ 解析失败（用户 2026-10-22 报障）
ZOOM_IMG_NAME = "zoom.png"       # 大图（900x600）⇒ 放大后**能拖动平移**
DEEP_DIR = "deep"                # **永远不展开**的子目录（用来验「搜整个项目」）
DEEP_NAME = "hidden_target.py"

# ---------------------------------------------------------------- 文件内容
CODE_TEXT = '#include <cstdio>\n\nint main() {\n    printf("hello from project browser\\n");\n    return 0;\n}\n'
MD_TEXT = (
    "# 项目浏览预览\n\n"
    "这是一份 **markdown** 文档。\n\n"
    "- 列表项一\n- 列表项二\n\n"
    "```mermaid\ngraph TD;\n  A[开始]-->B[结束];\n```\n"
)
TXT_TEXT = "这是一份纯文本笔记。\n第二行内容。\n"
# 二进制样本：NUL 字节 + 控制字符 ⇒ 前端按**内容**判成二进制。
BIN_BYTES = b"\x00\x01\x02\x03BINARY\x00\xff\xfe"
# 🔴 坏 SVG 样本：正文里的裸 `&` 在 XML 里非法 ⇒ 浏览器按 XML 解析会**整份拒收**
#    ⇒ 只能靠「读源码 + 容错解析 + 清洗」的兜底渲染才看得到图（用户 2026-10-21 报障）。
BAD_SVG_TEXT = (
    '<svg xmlns="http://www.w3.org/2000/svg" width="120" height="60" viewBox="0 0 120 60">\n'
    '  <rect x="0" y="0" width="120" height="60" fill="#eef"/>\n'
    '  <text x="10" y="35" font-size="14" fill="#333">A & B</text>\n'
    '</svg>\n'
)
# 🔴 坏 mermaid 样本（用户 2026-10-22 报障的**原样**内容）：
#    节点标签里有 Rust 属性宏 `#[path]` ⇒ 方括号撞上 mermaid 的节点形状语法
#    ⇒ 词法器直接报错 ⇒ 整份图渲染不出来（实测报错 "got 'SQS'"）。
BAD_MD_TEXT = (
    "# computeruse-sidecar/examples/isolation_probe\n\n"
    "> 最后更新：2026-09-26 16:53 ｜ 由收尾流程自动生成，**全量覆盖**，请勿手工编辑\n\n"
    "```mermaid\n"
    "graph TD\n"
    "    M[入口 isolation_probe.rs：模块文档 + #[path] mod 声明 + pub use + main] "
    "--> A[args.rs 参数解析与 probe 页启动校验]\n"
    "    A --> D[desktop.rs 步骤1~3：建用户桌面/启动目标/等窗口，步骤7清理]\n"
    "    D --> W[wins.rs 步骤0 基线窗口观测]\n"
    "    W --> R[report.rs 步骤6：JSON 报告组装落盘与结论打印]\n"
    "```\n"
)
SUB_TEXT = "import sys\n\ndef run():\n    return 'sub module'\n"
DEEP_TEXT = "DEEP_MARKER = 'deep hidden file'\n"


def make_png(w=16, h=16, rgb=(214, 96, 77)):
    """最小可用的真 PNG（自造，不依赖 Pillow）。"""
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw))
            + chunk(b"IEND", b""))
