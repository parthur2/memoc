"""cdp_smoke.py — 判定沙箱里的 memoc.exe 能否暴露 CDP 端口（原始证据）。

🔴 2026-10-24 沙箱化（原来这三个坑叠在一起才炸）：
  ① 跑的是**用户交付目录**那份 memoc.exe，还去改它的 config.yaml 注入 cdp_port=9222
     —— 用户 app 正开着时抢不到 9222，而且改的是**用户自己的配置**；
  ② CDP 连的可能是**用户的正式实例**（端口一样）⇒ 诊断结论根本不是沙箱的结论；
  ③ config.yaml / settings.json **已退役删除**（配置真源现在是 registry.db 的
     agent_config 表）⇒ 那段注入逻辑早已是死代码。
⇒ 现在一律跑 tmp/sbx_wsbsmoke 的副本，端口专用（9396），收尾只杀沙箱进程。
"""
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import sandbox_lib

ROOT = sandbox_lib.repo_root()
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_wsbsmoke")
CDP_PORT = 9396          # 专用端口：避开 9222（用户正式实例）与其它沙箱闸门


def main():
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    proc = sandbox_lib.start_app(SBX)
    print(f"[smoke] pid={proc.pid} sandbox={SBX} cdp_port={CDP_PORT}")
    try:
        for i in range(6):
            time.sleep(3)
            live = proc.poll() is None
            host, url = sandbox_lib.probe_cdp(CDP_PORT)
            print(f"[smoke] {3 * (i + 1)}s alive={live} "
                  f"CDP={'UP ' + url[:60] if url else 'down'}")
            if url:
                break
    finally:
        out = subprocess.run(["netstat", "-ano"], capture_output=True, text=True).stdout
        hits = [l for l in out.splitlines() if str(CDP_PORT) in l]
        print("[smoke] netstat %d 命中行:" % CDP_PORT)
        for l in hits:
            print("   " + l.strip())
        if not hits:
            print("   (无)")
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        sandbox_lib.kill_sandbox(SBX)
        print("[smoke] done")


if __name__ == "__main__":
    main()
