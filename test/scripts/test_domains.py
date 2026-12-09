# -*- coding: utf-8 -*-
"""test_domains.py —— 测试清单 + 「改了哪些文件 ⇒ 该跑哪些测试」映射的**唯一真源**。

全量一键测试 = L1 + L2 + L3。L3 一层就要十几分钟，但改一处小功能通常只影响其中一两个域
⇒ 全量跑是纯浪费 ⇒ 本文件把「清单」和「映射」都数据化：
DOMAINS（域 → 源路径前缀 + 该域要跑哪些测试）、L2_ITEMS（L2 全部可跑条目）、GATES（L3 全部闸门）。
（条目数以 `--audit` 的输出为准；这里不写死数字 —— 写死必腐坏。）

🔴 行为差异 = 配置数据（不是代码分支）：新增测试域 / 新增测试条目只改本文件，
   驱动脚本（scripts/test_memoc.ps1 / scripts/test_memoc_l3.ps1）只做「读表 + 筛选」。
   `--audit` 会查「清单有没有漏」：漏登记的测试文件 = 死测试（改坏了没人知道）。

用法：python test/scripts/test_domains.py --changed           # 受影响域（JSON）
      python test/scripts/test_domains.py --changed --list    # 可读清单
      python test/scripts/test_domains.py --all               # 全部域
      python test/scripts/test_domains.py --l2-items          # L2 条目（JSON，驱动脚本读它）
      python test/scripts/test_domains.py --gates             # L3 闸门（JSON，驱动脚本读它）
      python test/scripts/test_domains.py --audit             # 清单完整性审计（漏登记 ⇒ 非 0 退出）
"""
import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_gates import GATES  # L3 全部闸门清单（拆出：test_domains.py 已顶到 30KB 红线）

sys.stdout.reconfigure(errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WEBUI = os.path.join(ROOT, "webui")

# ---------------------------------------------------------------------------
# 域定义：id → {label, sources(触发前缀), l2(该域的 L2 条目), l3(该域的 L3 闸门脚本)}
#   sources 用 fnmatch 模式，匹配仓库相对路径（正斜杠）。
#   l2 里的名字必须与 L2_ITEMS 的 file 一致；l3 里的必须是 GATES 的 script 文件名。
# ---------------------------------------------------------------------------
# DOMAINS 大字典已拆到 _domains_data.py（30KB 红线）⇒ 这里只 import。
import os as _os, sys as _sys
_sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
from _domains_data import DOMAINS  # noqa: E402

# ---------------------------------------------------------------------------
# L2 全部可跑条目：file（相对 webui/）+ jsx（打包要不要 --jsx=automatic）+ desc（短标签）
#   🔴 「可跑」= 能单独 node 起来。projbrowser_v133/v134 是**被 projbrowser.test.mjs import
#   的子模块**（导出 run 由主文件调），不是独立条目 —— 漏登记会让它们被重复跑一遍。
# ---------------------------------------------------------------------------
L2_ITEMS = [
    {"file": "e2e/tasksteps.test.mjs", "jsx": 0, "desc": "解析 + 隐去 section + 5 态 + 挂载点契约"},
    {"file": "e2e/convhist.test.mjs", "jsx": 0, "desc": "对话历史索引条：常驻25px/无边框无背景/撑满/只列用户消息/横杠18-22-25px/竖向居中 静态契约"},
    {"file": "e2e/convscroll.test.mjs", "jsx": 0, "desc": "对话区滚动跟随：底部时流式增量自动跟到底 + 不在底部时不动视口 + 「跳到最新消息」按钮浮现与回底（真 DOM）"},
    {"file": "e2e/errguard.test.mjs", "jsx": 0, "desc": "错误边界（白屏止血）+ Composer 发送路径：区域出错只降级本区域（兄弟内容还在）+ 重试/自动恢复 + Enter 发送后图片与附件被清空（d is not a function 的回归）+ 复制不留残骸（真 DOM）"},
    {"file": "selftest-runmodel-hydrate.mjs", "jsx": 0, "desc": "历史回灌：trace 跟着 feed 一起重建（F5 后 Z4 TraceBar 不再空着）+ 失败原因取 errormsg + 空回灌不动 trace"},
    {"file": "e2e/toolcard-sub.test.mjs", "jsx": 0, "desc": "调度工具卡（agent_invoke/agent_spawn）：「展开全部」只在调度工具上且在卡内入参位置靠左 + 子 Agent 只留 .mb（无 .msg/.mav）两层（真 DOM）"},
    {"file": "e2e/statusbar.test.mjs", "jsx": 0, "desc": "顶栏 Z1：去掉「中断本轮」按钮与 conv/project 药丸 + ae-meta 的「每秒 x token」真 DOM 契约"},
    {"file": "e2e/auxpanels.test.mjs", "jsx": 0, "desc": "右侧辅助面板：JSON 形态工具调用折叠 + 工具卡失败原因 + 工具调用按 round 分组 + 警告/错误每行标题可展开"},
    {"file": "e2e/compress.test.mjs", "jsx": 0, "desc": "上下文压缩的界面：compress 事件 ⇒ compressing 起落 + 对话区「正在压缩上下文..」居中 + 没压缩时不渲染"},
    {"file": "e2e/session_switch.test.mjs", "jsx": 0, "desc": "切会话断链：busy 立即失败 / 后端跑完没 finish ⇒ 秒级报「事件通道中断」/ 孤儿工具卡不再成块渲染"},
    {"file": "e2e/session_restore.test.mjs", "jsx": 0, "desc": "切回会话的对账与补齐：库里最终稿补上本地半截正文 / 不吞本地未落库消息 / 缺尾部按库补齐 / 在跑时恢复轮号与计时 / 已结束且库里更全时收掉假的「运行中」"},
    {"file": "e2e/multi_session_run.test.mjs", "jsx": 0, "desc": "多会话并发与相互切换：切走不 reset / 两会话不串台 / 非 active sid 的回灌落位"},
    {"file": "e2e/ws_transport.test.mjs", "jsx": 0, "desc": "WS 通道前端契约：拿端口→连上才切通道 / sub 与 resume / 幂等去重 / 缺口补发 / gap 转对账 / 断线退避重连 / hello 自动订阅 / 接管补发（重放只给接管方 + 按 seq 排序）/ 接管请求在 socket 未就绪时于连上后补发 / pagehide 立刻断开"},
    {"file": "e2e/railaux.test.mjs", "jsx": 0, "desc": "最右 Z7 轨道：宽 45px + 按钮左右居中 + 高亮条贴左边缘；辅助区默认只显示「任务步骤」+ 页签带关闭钮；命令面板下方 4 颗 aux 页签启动器"},
    {"file": "e2e/pbdrawer.test.mjs", "jsx": 0, "desc": "项目浏览窄档抽屉：面板 < 500px ⇒ pb-tree 变右侧浮层 + 鼠标移右缘滑出 + 选中文件后自动收起"},
    {"file": "e2e/projbrowser.test.mjs", "jsx": 0, "desc": "项目浏览：左右分区（树220在右/预览在左）+ 预览分发 + 目录判定口径 + 树徽标 + 六项增强 静态契约"},
    {"file": "e2e/appbar.test.mjs", "jsx": 0, "desc": "AppBar 拖动/双击/三按钮 IPC 契约：恰好一条 start_drag + 拖动期间零发包 + drag_window 全程 0 次"},
    {"file": "e2e/picker.test.mjs", "jsx": 0, "desc": "项目选择器「新增项目」IPC 契约：原生目录对话框链路 + 搜索栏/旧表单已删 + 取消静默收场"},
    {"file": "e2e/modelendpoint.test.mjs", "jsx": 0, "desc": "模型管理端点路径：下拉含「现有端点」+ 选中的路径/自定义路径保存时要真的发 endpoint_save（is_default=1）"},
    {"file": "e2e/chunktext.test.mjs", "jsx": 0, "desc": "分块文本（lib/chunkText.js）纯函数契约：追加不改旧值 / 追加后仍是分块 / 前缀只 join 够用的块"},
    {"file": "e2e/streamdelta.test.mjs", "jsx": 0, "desc": "流式增量落到真 DOM：增量是分块存的 / 正文与 DOM 一致 / settle 收口正确 / 源码层锁死 memo + pushChunk"},
    {"file": "e2e/longtext.test.mjs", "jsx": 0, "desc": "长文本按页展开（真 DOM）：折叠态全文不进 DOM / 展开一页一页加 / 收起回一页"},
    {"file": "e2e/memguard.test.mjs", "jsx": 0, "desc": "内存高水位 ⇒ 页面主动降级（真 DOM）：思考块收起 / 长文本回一页 / 轮次窗口 12→3 / 回落恢复"},
    {"file": "e2e/vlist.test.mjs", "jsx": 0, "desc": "虚拟消息列表（变高，真 DOM）：只挂视口附近的一段 / 滚动窗口跟着走 / 按 id 跳转 / 锚点不跳变 / 观察集合只含当前挂着的节点"},
    {"file": "e2e/vlist-core.test.mjs", "jsx": 0, "desc": "虚拟列表内核数学（lib/vlist.js 纯函数）：偏移表 / indexAt / visibleRange / 估高均值 / 观察集合增量（按元素身份）/ 高度表跨会话失效判定"},
    {"file": "e2e/streammem.test.mjs", "jsx": 0, "desc": "流式增量内存/耗时回归（真 reducer + 真渲染）：12 轮 × 60 增量 × 8KB ⇒ 渲染耗时必须远低于旧实现（二次复杂度被 React.memo 断掉）"},
    {"file": "e2e/paste.test.mjs", "jsx": 0, "desc": "Composer 粘贴板：ctrl+v ⇒ 图片走后端 save_upfile 存成文件、文本进「文本n」tab；tab 可 × 掉；发送时拼出 <filelist type=img> 标签（真 DOM）"},
    {"file": "selftest-markdown.mjs", "jsx": 1, "desc": "对话区 Markdown 解析 + 渲染层"},    {"file": "selftest-toollog.mjs", "jsx": 0, "desc": "历史工具行 + 卡头摘要"},
    {"file": "selftest-subagent-history.mjs", "jsx": 0, "desc": "子 Agent 历史回灌（按父调度工具卡归组）+ 调度工具卡体裁剪 + 卡头标题 + 前后端字段契约"},
    {"file": "selftest-subagent-turn.mjs", "jsx": 0, "desc": "对话页 Agent 工具栏：子 Agent 只显示当前最新一轮（已结束的旧轮不显示）"},
    {"file": "e2e/logsub.test.mjs", "jsx": 0, "desc": "Z2 日志页子 Agent 区块：挂在派生它的那一轮之下 + 轮号空间独立(srN) + 告警标记 + 未挂载单独一组 + 只看告警/只看子 Agent 两个过滤器（真 DOM）"},
    {"file": "selftest-logboxes.mjs", "jsx": 0, "desc": "Z2 日志页方框区纯函数：圈号 ①②③ + 色阶组内归一（子 Agent 互比 / 轮次互比 / 主方框单算）+ rN/srN 轮号空间"},
    {"file": "e2e/logheat.test.mjs", "jsx": 0, "desc": "Z2 日志页方框区（热力图）：第一排主+子 Agent / 第二排轮次 + 5 档色阶 + 告警角标 + 点方框出轮次详情 + 左栏只列消息（真 DOM）"},
    {"file": "e2e/agentbar.test.mjs", "jsx": 0, "desc": "对话页右上角 Agent 工具栏：主 Agent 红 + 子 Agent 蓝方框 + 15px 圆角发光边 + 运行中才有流动光带（停下即静止）+ 选中态填充高亮 + 点方框切换（真 DOM）"},
    {"file": "e2e/agentconv.test.mjs", "jsx": 0, "desc": "点子 Agent ⇒ 对话区实时切到它的对话记录：默认显示主 Agent / 点子 Agent 换成它的轮次与正文 / 运行中无内容显示「正在运行…」/ 点主 Agent 切回（真 DOM）"},
    {"file": "selftest-logrdb.mjs", "jsx": 0, "desc": "「日志」页行模型"},
    {"file": "selftest-railexpand.mjs", "jsx": 0, "desc": "左栏展开记忆"},
    {"file": "selftest-roundblocks.mjs", "jsx": 0, "desc": "对话区分轮渲染 + 孤儿卡两档口径"},
    {"file": "selftest-chatdone.mjs", "jsx": 0, "desc": "收口空闲超时闸门"},
    {"file": "selftest-thinkticker.mjs", "jsx": 0, "desc": "思考块满行跑马灯"},
    {"file": "selftest-roundusage.mjs", "jsx": 0, "desc": "轮次上下文占用链路"},
    {"file": "selftest-settings.mjs", "jsx": 0, "desc": "设置页契约（模型下拉口径 / model_ref 键名 / 队列消费参数 / 上下文页签与压缩桥命令名）"},
    {"file": "selftest-runtime.mjs", "jsx": 0, "desc": "「语言与版本」浮层契约（横向页签 / 两张卡 / 数字ID / 家族标签 / 本地搜索 / 浮层自适应）"},
    {"file": "selftest-queue.mjs", "jsx": 1, "desc": "队列前端契约"},
    {"file": "selftest-queuesend.mjs", "jsx": 1, "desc": "发送决策（队列空⇒直接发送 / 非空⇒排队）+ 发送钮恒在"},
    {"file": "selftest-queueinsert.mjs", "jsx": 0, "desc": "队列插入/停止&插入的反馈：插入的乐观更新 + 三种反馈口径（不许静默）+ 中断反馈 + 子 Agent 终态回灌（源码契约）"},
    {"file": "selftest-subagents.mjs", "jsx": 0, "desc": "子 Agent 归属判定：刷新后当前轮轮号并集 / 父消息行号判定 / 认不到父调用的子 Agent 不再被丢弃"},
    {"file": "selftest-toolcall.mjs", "jsx": 0, "desc": "工具调用文本切分（裸标签/围栏/半截/不误伤内联代码）"},
    {"file": "selftest-bridgeruntime.mjs", "jsx": 0, "desc": "会话登记到后端运行时：chat_start 之前先发 create_session / 同一 sid 只登记一次 / 登记失败不阻断 chat_start"},
    {"file": "selftest-aux-tabs.mjs", "jsx": 0, "desc": "辅助区页签开关纯函数：默认只开「任务步骤」+ 打开追加/已开只切激活 + 关闭激活页签落到右邻/关空 ⇒ active=null"},
    {"file": "selftest-web-browser.mjs", "jsx": 0, "desc": "内置浏览器页签纯函数：本地路径判定 + file:// URL 生成 + 地址栏输入归一 + 前进/后退历史栈 + 目录里 html 文件筛选"},
    {"file": "selftest-mdlinks.mjs", "jsx": 0, "desc": "markdown 链接分类纯函数：网址/本地网页/本地文件/外部协议/锚点 + 相对路径按文档目录解析 + 默认打开方式 + 右键菜单项 + 本地路径转 file:// URL"},
    {"file": "selftest-filetabs.mjs", "jsx": 0, "desc": "文件查看子 tab 纯函数：打开/重复打开只切激活 + 上限 10 超限淘汰最早 + 逐个关闭与激活落点 + 同名文件显示名补目录"},
]

# 共享底座：被所有 L3 闸门 import ⇒ 改它必须跑全部 L3 域。
SHARED_BASIS = [
    "test/scripts/sandbox_lib.py",
    "test/scripts/mock_llm_lib.py",
    "test/scripts/tasksteps_lib.py",
    "test/scripts/gui_type.py",
    "test/scripts/gui_long_cdp.py",
    "test/scripts/proc_tools_asserts.py",
    "test/scripts/wsb_native_lib.py",
]

# 改了这些 ⇒ 必须跑 L1（C++ 单元层，storage 链静态库要重建）。
L1_TRIGGERS = [
    "src/**",
    "test/scripts/**/CMakeLists.txt",
    "test/scripts/**/*.cpp",
    "test/scripts/**/*.h",
]


def _norm(p):
    return p.replace("\\", "/")


def _match(path, patterns):
    for pat in patterns:
        if fnmatch.fnmatch(path, pat):
            return True
        # 支持 "dir/**" 匹配 "dir/a/b.c"
        if pat.endswith("/**") and path.startswith(pat[:-2] + "/"):
            return True
    return False


def changed_files(base="HEAD"):
    """git 改动的文件（已跟踪的修改 + 新增未跟踪）。"""
    out = set()
    p = subprocess.run(["git", "status", "--porcelain"], cwd=ROOT,
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    for line in p.stdout.splitlines():
        if len(line) < 4:
            continue
        fp = line[3:].strip()
        if " -> " in fp:
            fp = fp.split(" -> ")[-1]
        out.add(_norm(fp.strip('"')))
    if not out:
        p = subprocess.run(["git", "diff", "--name-only", base], cwd=ROOT,
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        for line in p.stdout.splitlines():
            if line.strip():
                out.add(_norm(line.strip()))
    return sorted(out)


def domains_for(files):
    """改动文件集合 ⇒ 受影响域集合。"""
    hit = set()
    shared = False
    l1_needed = False
    for f in files:
        if f in SHARED_BASIS:
            shared = True
        if _match(f, L1_TRIGGERS):
            l1_needed = True
        for did, spec in DOMAINS.items():
            if _match(f, spec["sources"]):
                hit.add(did)
    if shared:
        hit = set(DOMAINS.keys())
    return sorted(hit), l1_needed, shared


def webui_test_files():
    """webui 下所有测试文件（相对 webui/）：e2e/*.test.mjs + selftest-*.mjs。"""
    found = []
    e2e_dir = os.path.join(WEBUI, "e2e")
    if os.path.isdir(e2e_dir):
        for n in sorted(os.listdir(e2e_dir)):
            if n.endswith(".test.mjs"):
                found.append("e2e/" + n)
    for n in sorted(os.listdir(WEBUI)):
        if n.startswith("selftest-") and n.endswith(".mjs"):
            found.append(n)
    return found


def imported_modules(files):
    """被别的测试文件 import 的测试文件（= 子模块，不是独立条目）。"""
    mods = set()
    pat = re.compile(r"from\s+['\"]\./([^'\"]+\.test\.mjs)['\"]")
    for f in files:
        p = os.path.join(WEBUI, f.replace("/", os.sep))
        if not os.path.isfile(p):
            continue
        with open(p, "r", encoding="utf-8", errors="replace") as fh:
            for m in pat.finditer(fh.read()):
                mods.add("e2e/" + m.group(1))
    return mods


def audit():
    """清单完整性审计：返回问题清单（空 = 没问题）。"""
    problems = []
    l2_files = set(it["file"] for it in L2_ITEMS)
    gate_scripts = set(os.path.basename(g["script"]) for g in GATES)

    for it in L2_ITEMS:
        if not os.path.isfile(os.path.join(WEBUI, it["file"].replace("/", os.sep))):
            problems.append("L2 条目指向的文件不存在：%s" % it["file"])

    all_files = webui_test_files()
    subs = imported_modules(all_files)
    for f in all_files:
        if f in subs:
            continue
        if f not in l2_files:
            problems.append("测试文件没进 L2 清单（死测试）：%s" % f)

    for g in GATES:
        if not os.path.isfile(os.path.join(ROOT, g["script"].replace("/", os.sep))):
            problems.append("L3 闸门指向的脚本不存在：%s" % g["script"])

    for did, spec in DOMAINS.items():
        for f in spec["l2"]:
            if f not in l2_files:
                problems.append("域 %s 的 L2 条目 %s 不在 L2 清单里" % (did, f))
        for f in spec["l3"]:
            if f not in gate_scripts:
                problems.append("域 %s 的 L3 闸门 %s 不在闸门表里" % (did, f))

    for it in L2_ITEMS:
        if not any(it["file"] in spec["l2"] for spec in DOMAINS.values()):
            problems.append("L2 条目没被任何域引用（改动它不触发任何测试）：%s" % it["file"])

    for g in GATES:
        if g["live"] == 1:
            continue
        if not any(os.path.basename(g["script"]) in spec["l3"] for spec in DOMAINS.values()):
            problems.append("L3 闸门没被任何域引用（改动它不触发任何测试）：%s" % g["script"])

    return problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--changed", action="store_true", help="按 git 改动选域")
    ap.add_argument("--all", action="store_true", help="全部域")
    ap.add_argument("--list", action="store_true", help="可读清单输出")
    ap.add_argument("--base", default="HEAD", help="git 基准（默认 HEAD）")
    ap.add_argument("--l2-items", action="store_true", help="输出 L2 条目（JSON）")
    ap.add_argument("--gates", action="store_true", help="输出 L3 闸门（JSON）")
    ap.add_argument("--audit", action="store_true", help="清单完整性审计")
    ap.add_argument("--files", default="", help="直接指定改动文件（逗号分隔，优先于 git status）")
    args = ap.parse_args()

    if args.l2_items:
        print(json.dumps(L2_ITEMS, ensure_ascii=False, indent=1))
        return 0
    if args.gates:
        print(json.dumps(GATES, ensure_ascii=False, indent=1))
        return 0
    if args.audit:
        problems = audit()
        if problems:
            print("FAIL  清单完整性审计发现 %d 个问题：" % len(problems))
            for p in problems:
                print("   - %s" % p)
            return 1
        print("PASS  清单完整性审计通过：%d 个域 / %d 个 L2 条目 / %d 个 L3 闸门" %
              (len(DOMAINS), len(L2_ITEMS), len(GATES)))
        return 0

    if args.all:
        ids = sorted(DOMAINS.keys())
        l1_needed = True
        shared = False
        files = []
    elif args.files:
        # 显式指定改动文件：优先于 git status（工作树脏时也能确定性地选测）。
        files = sorted(set(_norm(f.strip()) for f in args.files.split(",") if f.strip()))
        ids, l1_needed, shared = domains_for(files)
    else:
        files = changed_files(args.base)
        ids, l1_needed, shared = domains_for(files)

    l2 = []
    l3 = []
    for did in ids:
        l2.extend(DOMAINS[did]["l2"])
        l3.extend(DOMAINS[did]["l3"])
    l2 = sorted(set(l2))
    l3 = sorted(set(l3))

    if args.list:
        print("[changed files] %d" % len(files))
        for f in files[:40]:
            print("   %s" % f)
        print("[domains] %s" % (", ".join(ids) if ids else "（无）"))
        for did in ids:
            print("  · %-18s %s" % (did, DOMAINS[did]["label"]))
        print("[l1 needed] %s" % l1_needed)
        print("[l2] %d 个：%s" % (len(l2), ", ".join(l2)))
        print("[l3] %d 个：%s" % (len(l3), ", ".join(l3)))
        return 0

    print(json.dumps({
        "files": files,
        "domains": ids,
        "domain_labels": {d: DOMAINS[d]["label"] for d in ids},
        "l1_needed": l1_needed,
        "shared_basis_changed": shared,
        "l2": l2,
        "l3": l3,
    }, ensure_ascii=False, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
