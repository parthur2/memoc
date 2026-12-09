# -*- coding: utf-8 -*-
"""verify_release_exe.py —— 「build\\release\\memoc.exe 是不是刚编译出来的那份」端到端核验。

核验三层（从弱到强）：
  A. 静态（针对**真实交付目录** build\\release\\）：
     A1 交付 exe 的 SHA256 == cmake 产物的 SHA256
     A2 cmake 产物是当次的（**问构建系统**判 up-to-date，不比 mtime —— 比 mtime 会误报）
     A3 交付 dist 含本轮新前端代码标记
  B. 进程：把 exe 真的跑起来，确认运行中的进程就是它。
  C. 功能（**决定性**）：对运行中的 app 调 read_ui_config，看回包 values 里有没有
     `ui.rail_expanded` —— 这个键是 2026-10-20 才加进 ui_config.cpp 的 kKnownKeys 的，
     **旧二进制不会回它** ⇒ 回包里出现它 == 跑起来的确实含最新代码。

🔴 默认**沙箱模式**：把 build\\release 整目录拷到 tmp\\sbx_verify 再跑（与交付 exe 逐字节相同），
   **不碰用户真实工作区**。`--direct` 才直接跑真实那份（会占用真实 workspace、弹真实窗口）。

只读：全程不改任何 registry（不写 ui_config）。

用法：
  python test/scripts/verify_release_exe.py            # 沙箱（默认，可挂一键回归）
  python test/scripts/verify_release_exe.py --direct   # 直接跑 build\\release 那份
"""
import argparse
import asyncio
import hashlib
import json
import os
import subprocess
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402

try:
    sys.stdout.reconfigure(errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REL = os.path.join(ROOT, "build", "release")
EXE = os.path.join(REL, "memoc.exe")
CMAKE_EXE = os.path.join(REL, "cmake", "Release", "memoc.exe")
SBX = os.path.join(ROOT, "tmp", "sbx_verify")
SBX_CDP_PORT = 9355
DIRECT_CDP_PORT = 9222
FAILS = []


def ok(name, cond, detail=""):
    print("%s  %s%s" % ("PASS" if cond else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not cond:
        FAILS.append(name)
    return cond


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def cmake_artifact_current():
    """问构建系统：cmake 产物（memoc 目标）是不是当次的。

    🔴 判据**不能**用「exe 的 mtime vs src 最新源码的 mtime」，两个坑：
      ① exe 的 mtime = **最后一次真实链接**的时刻（MSBuild 判 up-to-date 时不重链 ⇒ 时间戳不动）
         —— scripts/build.md 已写明单看时间戳会误判；
      ② src/apps/agent_cli*.cpp 只进 agent_cli.exe、**不进** memoc.exe ⇒ 改 apps 会误报
         「memoc 没重建」；而真没重建时也会被一起忽略 ⇒ 闸门形同虚设。
    正解 = 让 MSBuild 自己判 up-to-date（依赖图它最清楚，含头文件）。
    返回 (是否当次, 说明)
    """
    build_dir = os.path.join(REL, "cmake")
    if not os.path.isdir(build_dir):
        return False, "找不到构建树 %s" % build_dir
    before = os.path.getmtime(CMAKE_EXE) if os.path.exists(CMAKE_EXE) else None
    cmd = ["cmake", "--build", build_dir, "--config", "Release", "--target", "memoc", "--", "-m"]
    try:
        # 🔴 按**字节**捕获，不开 text=True：MSBuild 的输出里含中文，本机控制台是 GBK(936)，
        #    用 text=True 会让 subprocess 的读线程抛 UnicodeDecodeError（不影响返回值，但会刷栈）。
        r = subprocess.run(cmd, capture_output=True, timeout=900)
    except Exception as e:
        return False, "构建系统查询失败: %s" % e
    if r.returncode != 0:
        tail = (r.stdout or b"")[-400:].decode("utf-8", "replace")
        return False, "构建系统查询 rc=%d（构建本身可能坏了）%s" % (r.returncode, tail)
    if not os.path.exists(CMAKE_EXE):
        return False, "cmake 产物不存在: %s" % CMAKE_EXE
    after = os.path.getmtime(CMAKE_EXE)
    if before is None or after != before:
        return False, "本次构建重链了 ⇒ cmake 产物之前是旧的（跑 buildall.bat 重新构建+部署）"
    return True, "构建系统判定 up-to-date（未重链）"


def proc_list(path_prefix):
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='memoc.exe'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | "
          "ForEach-Object { \"$($_.ProcessId)|$($_.ExecutablePath)|$($_.CreationDate)\" }")
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps % path_prefix],
                             capture_output=True, text=True, timeout=30).stdout
    except Exception:
        return []
    return [l for l in out.splitlines() if l.strip()]


def kill_at(path_prefix):
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='memoc.exe'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | "
          "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }")
    try:
        subprocess.run(["powershell", "-NoProfile", "-Command", ps % path_prefix],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
    except Exception:
        pass


def wait_cdp(port, deadline=60.0, proc=None):
    t0 = time.time()
    while time.time() - t0 < deadline:
        if proc is not None and proc.poll() is not None:
            return False, "memoc 已退出 code=%s" % proc.returncode
        for h in ("127.0.0.1", "[::1]", "localhost"):
            try:
                urllib.request.urlopen("http://%s:%d/json/version" % (h, port), timeout=1).read()
                return True, "%.1fs via %s" % (time.time() - t0, h)
            except Exception:
                continue
        time.sleep(0.5)
    return False, "超时"


async def _cdp_read_ui_config(port):
    """连上运行中的 app，调 read_ui_config，把回包原样取回。"""
    import websockets
    page = None
    for h in ("127.0.0.1", "[::1]", "localhost"):
        try:
            data = json.loads(urllib.request.urlopen("http://%s:%d/json/list" % (h, port), timeout=5).read())
        except Exception:
            continue
        for t in data:
            if t.get("type") == "page" and "devtools" not in (t.get("url") or ""):
                page = t
                break
        if page:
            break
    if not page:
        return None, "没找到可调试的 page target"

    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    n = 0

    async def ev(expr):
        nonlocal n
        n += 1
        await ws.send(json.dumps({"id": n, "method": "Runtime.evaluate",
                                   "params": {"expression": expr, "returnByValue": True,
                                              "awaitPromise": True}}))
        while True:
            m = json.loads(await ws.recv())
            if m.get("id") == n:
                return (m.get("result") or {}).get("result", {}).get("value")

    try:
        sent = await ev(
            "(function(){"
            "window.__v={res:null};"
            "var o=window.onCppResult;"
            "window.onCppResult=function(r){"
            "  if(r&&String(r.reqId)==='9001'){window.__v.res=r;}"
            "  return o?o(r):false;};"
            "if(typeof window.cppBridge!=='function'){return 'NO_BRIDGE';}"
            "window.cppBridge('read_ui_config','{}','','9001','__global__');"
            "return 'sent';})()")
        if sent == "NO_BRIDGE":
            return None, "页面里没有 window.cppBridge（不是 memoc 壳？）"
        for _ in range(40):
            await asyncio.sleep(0.3)
            v = await ev("JSON.stringify(window.__v && window.__v.res)")
            if v and v != "null":
                return json.loads(v), None
        return None, "12s 内没等到 read_ui_config 回包"
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--direct", action="store_true",
                    help="直接跑真实的 build\\release\\memoc.exe（占用真实 workspace；默认用沙箱副本）")
    args = ap.parse_args()

    print("=== verify_release_exe（build\\release\\memoc.exe 是不是最新的）===")
    print("交付 exe = %s" % EXE)

    # ---------- A. 静态核对（真实交付目录）----------
    if not os.path.exists(EXE):
        print("FAIL  交付 exe 不存在: %s" % EXE)
        return 1
    # 🔴 顺序有讲究：**先问构建系统，再比 SHA256**。
    #    若构建系统判定要重链（源码确实比产物新），重链后 cmake 产物会变 ⇒ SHA 比对自然不等
    #    ⇒ A1 报「交付目录那份是旧的，需重新部署」，A2 报「之前是旧的」—— 两句话都说清楚。
    cur, detail = cmake_artifact_current()
    h_exe = sha256(EXE)
    h_cmake = sha256(CMAKE_EXE) if os.path.exists(CMAKE_EXE) else None
    ok("A1 交付 exe == cmake 产物（SHA256）", h_cmake == h_exe,
       "交付=%s 产物=%s" % (h_exe[:12], (h_cmake or "-")[:12]))
    ok("A2 cmake 产物是当次的（问构建系统）", cur, detail)

    # 前端产物里应含本轮新代码的标记（rail_expanded 只在新版 lib/railExpand.js 里）
    marker_found = False
    for root, _d, files in os.walk(os.path.join(REL, "dist")):
        for fn in files:
            if fn.endswith(".js"):
                p = os.path.join(root, fn)
                try:
                    with open(p, "rb") as f:
                        if b"rail_expanded" in f.read():
                            marker_found = True
                            print("      前端新代码标记命中: %s" % p)
                except OSError:
                    pass
    ok("A3 交付 dist 含本轮新前端代码（rail_expanded）", marker_found)

    # ---------- B/C. 真跑起来 ----------
    if args.direct:
        run_dir, port, exe_path = REL, DIRECT_CDP_PORT, EXE
        kill_at(REL)
        time.sleep(1.0)
        env = os.environ.copy()
        env["PATH"] = REL + os.pathsep + env.get("PATH", "")
        proc = subprocess.Popen([exe_path], cwd=run_dir, env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        run_dir, port = SBX, SBX_CDP_PORT
        kill_at(SBX)
        sandbox_lib.make_sandbox(REL, SBX, SBX_CDP_PORT)
        exe_path = os.path.join(SBX, "memoc.exe")
        proc = sandbox_lib.start_app(SBX)
    print("[memoc] 启动 pid=%d（%s，CDP %d）" % (proc.pid, run_dir, port))
    try:
        ready, why = wait_cdp(port, 60.0, proc)
        if not ready:
            print("FAIL  CDP 未就绪：%s" % why)
            return 1
        print("[cdp] 就绪 %s" % why)
        time.sleep(4.0)

        paths = [p.split("|")[1] for p in proc_list(run_dir)]
        ok("B1 运行中的进程就是刚编出来的那份 exe",
           exe_path.lower() in [p.lower() for p in paths],
           "进程数=%d 路径=%s" % (len(paths), sorted(set(paths))[:2]))

        res, err = asyncio.run(_cdp_read_ui_config(port))
        if res is None:
            ok("C1 read_ui_config 回包含 ui.rail_expanded（= 新二进制）", False, err or "无回包")
        else:
            values = res.get("values") or {}
            has = "ui.rail_expanded" in values
            ok("C1 read_ui_config 回包含 ui.rail_expanded（= 新二进制）", has,
               "values 共 %d 键" % len(values))
            ok("C2 回包 ok=true", res.get("ok") is True, "ok=%s" % res.get("ok"))
            if has:
                print("      ui.rail_expanded = %r" % values.get("ui.rail_expanded"))
        return 1 if FAILS else 0
    finally:
        kill_at(run_dir)
        time.sleep(1.0)


if __name__ == "__main__":
    rc = main()
    print("\n== verify_release_exe: PASS %d / FAIL %d ==" % (5 - len(FAILS), len(FAILS)))
    sys.exit(rc)
