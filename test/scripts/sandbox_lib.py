# -*- coding: utf-8 -*-
"""sandbox_lib.py —— 桌面端 E2E 的**沙箱生命周期**共享底座（隔离副本 + CDP 端点 + 只杀自己）。

为什么抽出来：沙箱化那段（复制 build/release → 沙箱、改写项目路径、专用 CDP 端口、
按 ExecutablePath 只杀沙箱实例）在本仓已有 3~4 份拷贝，每份都容易走样
（历史上就出过「按镜像名全杀 ⇒ 把用户正式实例一起杀掉」的事故）⇒ 收成一份。

🔴 三个铁律（都在本文件里统一实现，别在调用方另写）：
  1. **不碰用户真实工作区** —— 一律跑在 tmp/sbx_* 的副本上。
  2. **只杀自己沙箱的进程** —— 按 ExecutablePath 前缀过滤，不按进程名。
  3. **CEF 的 DevTools 端点只绑 IPv6 回环**（本机实测：netstat 见 `::1:9222`，
     `127.0.0.1:9222` 无）⇒ 逐个候选主机探，谁通用谁。

🔴 第 4 条（踩过）：**沙箱里不止主程序一个进程** —— app 还会拉起 CEF 的 JS 运行时
  `node.exe`（沙箱副本里那个）。它跟主程序是**父子关系**，主程序被 terminate 掉之后
  它还活着 ⇒ 一直锁着沙箱里的 `node.exe` ⇒ `shutil.rmtree(ignore_errors=True)`
  静默删不掉 ⇒ 下一次 `copytree` 撞「WinError 183 目录已存在」。
  ⇒ 沙箱进程必须**按 EXE 名单一起杀**（见 SANDBOX_EXES），且删目录要重试 + 报错。
"""
import glob
import inspect
import json
import os
import shutil
import sqlite3
import stat
import subprocess
import sys
import time
import urllib.request

# 🔴 第 5 条铁律（踩过）：**Windows 控制台是 GBK(936)** ⇒ 脚本里打印 ⇒/✓/✗/− 这类符号
#   会抛 UnicodeEncodeError，而崩溃点在 print 而不在断言 ⇒ 表现为"莫名其妙的红"，
#   且**断言全过也白搭**（真实案例：verify_convhist.py 在一键回归里崩在打印 ⇒ 上）。
#   这里统一降级错误处理（只改 errors，不改编码 ⇒ 中文仍正常显示），所有沙箱脚本受益。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass

# 候选主机：本机 CEF 只绑 ::1，但 127.0.0.1 / localhost 也要试（各机不同）。
CDP_HOSTS = ("127.0.0.1", "[::1]", "localhost")


def repo_root():
    """仓库根目录（本文件在 <repo>/test/scripts/ 下 ⇒ 上溯三级）。

    🔴 为什么集中在这里（踩过）：各脚本自己手写 `os.path.dirname(...)` 链时，
       **层数随脚本所在子目录不同而不同**（test/scripts/ 下是 3 级，
       test/scripts/<子目录>/ 下要 4 级）⇒ 少写一级 ⇒ ROOT 变成 <repo>/test
       ⇒ SRC 指向 <repo>/test/build/release（不存在）⇒ 闸门直接 FileNotFoundError。
    """
    return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# 沙箱里会跑起来的可执行文件（按文件名 + 沙箱路径前缀定位）。
SANDBOX_EXES = ("memoc.exe", "node.exe")


def probe_cdp(port):
    """任一候选主机能通即算就绪 → (host, ws_url)；都不通 → (None, None)。"""
    for h in CDP_HOSTS:
        try:
            raw = urllib.request.urlopen("http://%s:%d/json/version" % (h, port), timeout=0.8).read()
            v = json.loads(raw)
            if v.get("webSocketDebuggerUrl"):
                return h, v["webSocketDebuggerUrl"]
        except Exception:
            continue
    return None, None


# 🔴 第 6 条铁律（2026-10-22 踩过）：**CEF 页面可能处于 hidden 状态** ⇒ Chromium 会
#   **冻结动画时钟**（实测 document.timeline.currentTime 恒为 0）⇒ **CSS transition 永不推进**
#   ⇒ 量到的永远是「过渡起始值」（真实案例：hover 的刻度应 25px，隐藏页里量出来恒 18px）
#   ⇒ 看着像「产品坏了」，其实**产品是对的**（页面可见时立刻量到 25px / 邻条 22px）。
#   ⇒ 测任何「过渡 / 动画驱动的样式」之前，必须先把页面拉成可见。
JS_VISIBILITY = "(() => JSON.stringify({vis: document.visibilityState, hidden: document.hidden}))()"


async def make_page_visible(call):
    """把页面拉成可见（解冻动画时钟）。call = 各测试自己的 CDP 调用函数。

    手段：CDP `Emulation.setFocusEmulationEnabled`（实测能让 visibilityState 变 visible，
    动画时钟随之走动）；`Page.setWebLifecycleState('active')` 一并试（best effort）。
    返回 True = 已下发（不代表一定可见，调用方仍要用 JS_VISIBILITY 复核）。
    """
    for method, params in (("Emulation.setFocusEmulationEnabled", {"enabled": True}),
                            ("Page.setWebLifecycleState", {"state": "active"})):
        try:
            await call(method, params)
        except Exception:
            pass
    return True


def port_free(port):
    for h in CDP_HOSTS:
        try:
            urllib.request.urlopen("http://%s:%d/json/version" % (h, port), timeout=0.4).read()
            return False
        except Exception:
            continue
    return True


def wait_cdp(port, deadline=45.0, proc=None):
    """等 CDP 就绪 → (ok, ws_url, why)。"""
    t0 = time.time()
    while time.time() - t0 < deadline:
        if proc is not None and proc.poll() is not None:
            return False, None, "memoc 已退出 code=%s" % proc.returncode
        host, url = probe_cdp(port)
        if url:
            return True, url, "%.1fs via %s" % (time.time() - t0, host)
        time.sleep(0.4)
    return False, None, "超时"


def _stop_by_exe(exe_name, sbx_dir):
    """按「进程名 + 沙箱路径前缀」杀进程（不按进程名单独杀，避免误伤用户正式实例）。"""
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='%s'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | "
          "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }")
    try:
        subprocess.run(["powershell", "-NoProfile", "-Command", ps % (exe_name, sbx_dir)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
    except Exception:
        pass


def kill_sandbox_procs(sbx_dir, port):
    """杀掉**沙箱目录里跑起来的全部进程**（主程序 + CEF 的 node.exe 子进程）。

    只杀主程序是不够的：node.exe 会活下来锁住沙箱里的可执行文件（见模块头说明）。
    返回端口是否已松开。
    """
    for exe in SANDBOX_EXES:
        _stop_by_exe(exe, sbx_dir)
    for _ in range(40):          # 等端口真的松开（CEF 释放端口有延迟）
        if port_free(port):
            return True
        time.sleep(0.5)
    return False


def rmtree_force(path):
    """删目录树：只读文件先摘掉只读位再删，删不掉的（被占用）跳过不抛。

    🔴 Windows 上只读文件 rmtree 直接 PermissionError（踩过）：沙箱里 copy2 会把
    git promisor pack 的**只读位**一起带过来 ⇒ 下一轮清理删不掉 ⇒ copytree 覆盖时
    报 Permission denied ⇒ 真机启动冒烟闸门**第二次跑必假红**（与被测功能无关）。
    """
    def _fix(func, p, exc):
        try:
            os.chmod(p, stat.S_IWRITE)
            func(p)
        except OSError:
            pass
    if not os.path.exists(path):
        return
    # 🔴 不能用 hasattr(shutil.rmtree, "onexc") 判版本：函数对象上没有参数属性 ⇒ 永远 False。
    if "onexc" in inspect.signature(shutil.rmtree).parameters:
        shutil.rmtree(path, onexc=_fix)
    else:
        shutil.rmtree(path, onerror=_fix)


def kill_sandbox(sbx_dir):
    """删旧沙箱目录（被占用时重试；仍删不掉就把锁住的文件名报出来）。

    🔴 绝不用 `shutil.rmtree(..., ignore_errors=True)` 一把梭：失败是**静默**的，
    下一行 copytree 才会炸成「目录已存在」，报错点离真因十万八千里。
    """
    for _ in range(4):
        rmtree_force(sbx_dir)
        if not os.path.exists(sbx_dir):
            return True
        time.sleep(1.0)
    locked = []
    for root, _dirs, files in os.walk(sbx_dir):
        for f in files:
            try:
                os.remove(os.path.join(root, f))
            except OSError:
                locked.append(os.path.join(root, f))
        if len(locked) >= 5:
            break
    print("[sandbox] 沙箱目录删不掉，被占用文件：%s" % (locked[:5] or "（未知）"))
    return not os.path.exists(sbx_dir)


def purge_project_dbs(sbx_dir):
    """清掉沙箱里的项目库：**主文件 + SQLite 的 -wal/-shm 边车**一起删。

    🔴 只删主文件是不够的（踩过）：SQLite 打开「空主库 + 残留 WAL」时会把 WAL 的页
    重放回来 ⇒ 用户的真实会话在沙箱里**复活** ⇒ 依赖「沙箱是干净的」的闸门会抓到
    真实会话的内容 ⇒ 随机假红。
    实测：verify_md_table 抓到真实工作区里那条带 Markdown 表格的天气会话（杭州/南京），
    导致「数据行 3 行」「表格前后段落没被吞掉」三条断言假红。
    ⇒ 边车文件（-wal / -shm）必须一起删。
    """
    n = 0
    for db in glob.glob(os.path.join(sbx_dir, ".memoc", "workspace", "*", "*", "project.db*")):
        try:
            os.remove(db)
            n += 1
        except OSError:
            pass
    return n


def sandbox_app_name(sbx_dir):
    r"""沙箱专属的 crashpad AppName（由沙箱目录名推出来）。

    🔴 为什么每个沙箱都要独立的 AppName：crashpad 的 dump 目录是
       %LOCALAPPDATA%\<AppName>\User Data\Crashpad\reports
       ⇒ AppName 相同 ⇒ **所有沙箱的 dump 都落进用户真实目录**（实测：boot/crash/memg
       三个沙箱各留下一批 .dmp ⇒ 用户以为是自己崩的，其实是测试产物）。
    口径：sbx_xxx ⇒ memoc_sbx_xxx。
    """
    base = os.path.basename(os.path.normpath(sbx_dir))
    return "memoc_sbx_" + (base[4:] if base.startswith("sbx_") else base)


def isolate_crashpad(sbx_dir):
    """把沙箱里 crash_reporter.cfg 的 AppName 改成沙箱专属名 ⇒ dump 不落用户目录。

    返回改后的 AppName（读不到文件返回空串）。
    """
    path = os.path.join(sbx_dir, "crash_reporter.cfg")
    name = sandbox_app_name(sbx_dir)
    if not os.path.exists(path):
        return ""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    out = []
    for ln in lines:
        if ln.strip().lower().startswith("appname="):
            out.append("AppName=%s" % name)
        else:
            out.append(ln)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    return name


def make_sandbox(src_release, sbx_dir, cdp_port, extra_config=None, drop_desc_keys=False):
    """复制 build/release → 沙箱；项目路径改写到沙箱内；写 webview.* 配置。

    src_release  —— 源目录（build/release）
    sbx_dir      —— 沙箱目录（tmp/sbx_xxx）
    cdp_port     —— 沙箱专用 CDP 端口
    extra_config —— [(keypath, keyname, val)] 追加/覆盖 agent_config 行
    drop_desc_keys —— True 时删掉 agent.tool.desc 三行（让 app 自己重新种 ⇒ 验的是种子路径）
    """
    kill_sandbox_procs(sbx_dir, cdp_port)   # 先杀干净（含 node.exe 子进程）
    kill_sandbox(sbx_dir)
    shutil.copytree(src_release, sbx_dir,
                    ignore=shutil.ignore_patterns("logs", "trash", ".trash",
                                                 "*.log", "cefdata*"),
                    dirs_exist_ok=True)
    os.makedirs(os.path.join(sbx_dir, "logs"), exist_ok=True)
    isolate_crashpad(sbx_dir)   # dump 落到沙箱专属目录 ⇒ 不污染用户真实目录
    reg = os.path.join(sbx_dir, ".memoc", "workspace", "registry.db")
    if not os.path.exists(reg):
        raise SystemExit("沙箱 registry.db 不存在: %s" % reg)
    wsdir = os.path.join(sbx_dir, "workspace")
    purge_project_dbs(sbx_dir)
    con = sqlite3.connect(reg)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist").fetchall()
        # 🔴 同名项目（display_name 相同，如多次跑 agent_cli 建出来的）会让沙箱路径撞车：
        #    path_key 是 UNIQUE ⇒ 改写第二个时 IntegrityError ⇒ 闸门假红（与被测功能无关）。
        #    ⇒ 重名时给路径加 project_id 后缀；单名项目路径保持原样（既有断言不受影响）。
        name_count = {}
        for pid, name in rows:
            base = name if name else str(pid)
            name_count[base] = name_count.get(base, 0) + 1
        for pid, name in rows:
            # 路径必须写成 app 自己算出来的**正斜杠**形式，并同步改 path_key
            # （项目按 path_key 精确匹配，反斜杠 ⇒ 另建同名项目 ⇒ 同一目录两个项目）。
            base = name if name else str(pid)
            d = os.path.join(wsdir, base if name_count[base] == 1 else base + "_" + str(pid))
            d = d.replace("\\", "/")
            os.makedirs(d, exist_ok=True)
            con.execute("UPDATE projectlist SET path=?, path_key=? WHERE project_id=?", (d, d, pid))
        now_ms = int(time.time() * 1000)
        kv = [("webview", "cdp_port", str(cdp_port)),
              ("webview", "project_scope", "shared")]
        kv.extend(extra_config or [])
        for keypath, keyname, val in kv:
            con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                        "VALUES(?,?,?,?,?) ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                        (keypath, keyname, val, now_ms, now_ms))
        if drop_desc_keys:
            con.execute("DELETE FROM agent_config WHERE keypath='agent.tool.desc'")
        con.commit()
    finally:
        con.close()
    return reg


def seed_mock_model(reg_path, base_url, model_id, provider="mock", api_key="mock-key",
                    context_window=131072, max_output=2048):
    """在**沙箱** registry.db 里种一个指向本地 mock LLM 的默认模型。

    🔴 为什么必须有这个：老脚本靠改 `settings.json` 的 baseurl 把 LLM 指到 mock ——
       但 settings.json / config.yaml **已退役删除**（配置真源现在是 registry.db 的
       agent_config + models 表）⇒ 那个改法早就是死代码 ⇒ LLM 走真端点 ⇒
       mock 的慢流/快速流根本没被走到 ⇒ 断言恒挂或恒假绿。
    🔴 ux_models_default 是**部分唯一索引**（全库仅允许 1 行 is_default=1）
       ⇒ 沙箱里已有的默认模型会挡住插入 ⇒ 先全清再种自己的。
    返回种进去的 model_id。
    """
    now = int(time.time() * 1000)
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        cur.execute("DELETE FROM models WHERE model_id=?", (model_id,))
        cur.execute("DELETE FROM providers WHERE name=?", (provider,))
        cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute(
            "INSERT INTO providers (name, display_name, api_type, base_url, api_key, api_format,"
            " status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?)",
            (provider, provider, "openai", base_url, api_key, "chat_completions", 1, 999,
             "{}", now, now))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default,"
            " status, sort_order) VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default,"
            " status, context_window, max_output, pricing, extra, sort_order, created_at,"
            " updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, model_id, model_id, "text", 1, 1, context_window, max_output, "{}", "{}",
             999, now, now))
        con.commit()
    finally:
        con.close()
    return model_id


def set_default_model(reg_path, model_id):
    """把 registry.db 里某个已有模型设为**默认**（其余清掉 is_default）。

    用途：某些闸门要连**本机真 LLM**（不是 mock），但交付 registry 的默认模型是
    云端模型（要 API key、结果不可复现）⇒ 在沙箱里把默认指到本机那条即可，
    既不改用户的库，又让闸门可复现。
    """
    now = int(time.time() * 1000)
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute("UPDATE models SET is_default=1 WHERE model_id=?", (model_id,))
        cur.execute("UPDATE models SET updated_at=? WHERE model_id=?", (now, model_id))
        con.commit()
    finally:
        con.close()
    return model_id


def seed_extra_model(reg_path, model_id, provider="mock", is_default=0, display_name=None,
                     context_window=131072, max_output=2048):
    """在**已有**供应商下再种一个模型行，返回它的 **mid**（模型行主键）。

    用途：闸门要验「按 mid 选模型」（设置页「上下文」页的压缩测试台模型选择器）
    ⇒ 得有**第二个**模型行可选（第一个是 is_default=1 的那行）。

    🔴 返回的是 mid（models.mid），不是模型名 —— 模型名的唯一标识是 mid
       （名字可跨供应商重名）。调用方拿这个 mid 去调 run_compress_test。
    """
    now = int(time.time() * 1000)
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        row = cur.execute("SELECT id FROM providers WHERE name=?", (provider,)).fetchone()
        if not row:
            raise RuntimeError("供应商不存在：%s（先调 seed_mock_model）" % provider)
        pid = row[0]
        cur.execute("DELETE FROM models WHERE model_id=?", (model_id,))
        if is_default:
            cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default,"
            " status, context_window, max_output, pricing, extra, sort_order, created_at,"
            " updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, model_id, display_name or model_id, "text", is_default, 1, context_window,
             max_output, "{}", "{}", 998, now, now))
        con.commit()
        mid = cur.execute("SELECT mid FROM models WHERE model_id=?", (model_id,)).fetchone()[0]
        return mid
    finally:
        con.close()


def resize_app_window(title="memoc", width=1280, height=820):
    """把沙箱 app 窗口放大到指定尺寸 → True/False。

    🔴 为什么必须放大（实测）：默认窗口 900×700 时，**Z2「日志」页只分到 270px 宽**
       （`.lg-body` 149px ⇒ 明细行 78px），而且底部常驻的对话区输入框（.comp）会
       **盖住树的下方** ⇒ 真鼠标点「展开原文」按下去命中的是输入框，元素根本不命中。
       放大到 1280×820 后 Z2 页 575px、树 365px，输入框落到树下方 ⇒ 真点击正常命中。
    """
    try:
        import ctypes
        u = ctypes.windll.user32
        hwnd = u.FindWindowW(None, title)
        if not hwnd:
            return False
        u.MoveWindow(hwnd, 40, 40, width, height, True)
        return True
    except Exception:
        return False


def start_app(sbx_dir, extra_env=None):
    """起沙箱里的 memoc.exe → Popen。

    extra_env —— 追加的环境变量（如闸门要临时降低某个阈值）。
    """
    exe = os.path.join(sbx_dir, "memoc.exe")
    env = os.environ.copy()
    env["PATH"] = sbx_dir + os.pathsep + env.get("PATH", "")
    env["PROC_SOFTWARE_RENDER"] = "1"   # 沙箱无 GPU：不设会反复崩 CEF GPU 子进程
    for k, v in (extra_env or {}).items():
        env[str(k)] = str(v)
    return subprocess.Popen([exe], cwd=sbx_dir, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
