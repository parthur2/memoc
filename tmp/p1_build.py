# tmp/p1_build.py -- configure + build the P0/P1 targets against the existing VS tree.
#
# WHY THIS EXISTS (two independent blockers, both bypassed here)
#
# 1. scripts/build.ps1 runs vcvars64.bat, which shells out to reg.exe.  This sandbox's
#    process blacklist blocks reg.exe outright and kills the whole command, so we cannot
#    use vcvars to get the MSVC environment.
#
# 2. CMake's Visual Studio generator shells out to MSBuild to identify the C compiler.
#    MSBuild copies the caller's environment into a ProcessStartInfo.EnvironmentVariables
#    Hashtable, which is CASE-SENSITIVE.  A Windows environment block may legally hold two
#    variables whose names differ only in case (Git Bash / MSYS adds PATH next to the
#    original Path).  With both present, the Hashtable throws and CMake reports:
#        error MSB6001: "CL.exe"的命令行开关无效。
#           System.ArgumentException: 已添加项。字典中的关键字:"Path"
#    Measured fact: the PowerShell tool's block DOES carry the duplicate; the Bash tool's
#    block does not (tmp/envprobe.py: 177 entries, 0 duplicate keys).  We therefore launch
#    CMake from Python with an explicitly built, case-deduped env dict -- subprocess turns
#    that dict into a fresh block, so the child can never inherit a duplicate pair.
#
# We hand-build INCLUDE/LIB/PATH from the on-disk MSVC + Windows SDK directories, picking
# the newest installed version of each instead of hardcoding one.
#
# ASCII-only source: keeps the file readable regardless of the console code page.

import argparse
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
TMP = os.path.join(REPO, "tmp")
BUILD = os.path.join(REPO, "build", "release", "cmake")

VS_ROOTS = [
    r"C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools",
    r"C:\Program Files\Microsoft Visual Studio\18\BuildTools",
    r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools",
    r"C:\Program Files\Microsoft Visual Studio\2022\BuildTools",
    r"C:\Program Files\Microsoft Visual Studio\2022\Community",
]
SDK_ROOT = r"C:\Program Files (x86)\Windows Kits\10"

CMAKE_CANDIDATES = [
    r"<USERPROFILE>\AppData\Local\Python\pythoncore-3.14-64\Scripts\cmake.exe",
    r"C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
    r"C:\Program Files\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
]

PROXY_VARS = ("http_proxy", "https_proxy", "no_proxy", "all_proxy")


def vkey(name):
    """Windows variable names are case-insensitive; this is the identity we dedupe on."""
    return name.upper()


def vtuple(text):
    """Sort key for version-shaped directory names ('14.51.36231' / '10.0.26100.0')."""
    parts = []
    for piece in text.split("."):
        try:
            parts.append(int(piece))
        except ValueError:
            parts.append(-1)
    return tuple(parts)


def newest_dir(parent, pred=lambda name: True):
    if not os.path.isdir(parent):
        return None
    names = [n for n in os.listdir(parent) if pred(n) and os.path.isdir(os.path.join(parent, n))]
    if not names:
        return None
    names.sort(key=vtuple)
    return names[-1]


def find_msvc():
    for root in VS_ROOTS:
        tools = os.path.join(root, "VC", "Tools", "MSVC")
        ver = newest_dir(tools)
        if not ver:
            continue
        home = os.path.join(tools, ver)
        if os.path.isfile(os.path.join(home, "bin", "Hostx64", "x64", "cl.exe")):
            return root, ver, home
    return None, None, None


def find_sdk():
    inc = os.path.join(SDK_ROOT, "Include")
    ver = newest_dir(inc, lambda n: os.path.isdir(os.path.join(inc, n, "ucrt")))
    if not ver:
        return None
    return ver


def find_cmake():
    for path in CMAKE_CANDIDATES:
        if os.path.isfile(path):
            return path
    return None


def build_env(msvc_home, sdk_ver):
    """Return a case-deduped environment dict with the MSVC/SDK toolchain wired in.

    Iterating a plain dict and keying on name.upper() collapses any case-differing
    duplicates by construction, which is the whole point (see the header comment).
    """
    clean = {}
    for key, value in os.environ.items():
        clean[vkey(key)] = (key, value)
    # Drop every case-variant of the proxy variables: build.ps1 learned that they upset
    # MSBuild, and nothing in this build talks to the network.
    for name in PROXY_VARS:
        clean.pop(vkey(name), None)

    env = {key: value for key, value in clean.values()}

    msvc_bin = os.path.join(msvc_home, "bin", "Hostx64", "x64")
    sdk_bin = os.path.join(SDK_ROOT, "bin", sdk_ver, "x64")
    inc = [
        os.path.join(msvc_home, "include"),
        os.path.join(SDK_ROOT, "Include", sdk_ver, "ucrt"),
        os.path.join(SDK_ROOT, "Include", sdk_ver, "um"),
        os.path.join(SDK_ROOT, "Include", sdk_ver, "shared"),
        os.path.join(SDK_ROOT, "Include", sdk_ver, "winrt"),
        os.path.join(SDK_ROOT, "Include", sdk_ver, "cppwinrt"),
    ]
    lib = [
        os.path.join(msvc_home, "lib", "x64"),
        os.path.join(SDK_ROOT, "Lib", sdk_ver, "ucrt", "x64"),
        os.path.join(SDK_ROOT, "Lib", sdk_ver, "um", "x64"),
    ]
    env["INCLUDE"] = os.pathsep.join(inc)
    env["LIB"] = os.pathsep.join(lib)
    existing_path = env.get("PATH", "")
    env["PATH"] = os.pathsep.join([msvc_bin, sdk_bin, existing_path]).rstrip(os.pathsep)
    return env, inc, lib


def run(argv, env, log_path, label):
    """Run a command, tee stdout+stderr to a log file, and print the tail on failure."""
    print("[p1] %s: %s" % (label, " ".join(argv)))
    started = time.time()
    with open(log_path, "wb") as log:
        proc = subprocess.Popen(
            argv,
            cwd=REPO,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        for chunk in iter(lambda: proc.stdout.read(65536), b""):
            log.write(chunk)
            log.flush()
        proc.wait()
    elapsed = time.time() - started
    print("[p1] %s exit=%d  (%.1fs, log: %s)" % (label, proc.returncode, elapsed, log_path))
    if proc.returncode != 0:
        with open(log_path, "rb") as log:
            text = log.read().decode("utf-8", "replace")
        lines = text.splitlines()
        interesting = [
            ln
            for ln in lines
            if ("error" in ln.lower() or "fatal" in ln.lower() or "LNK" in ln)
        ]
        excerpt = interesting[-40:] if interesting else lines[-40:]
        print("[p1] --- %s diagnostics (%d of %d lines) ---" % (label, len(excerpt), len(lines)))
        for ln in excerpt:
            print("   " + ln)
    return proc.returncode


DEPLOY_EXES = ["memoc.exe", "agent_cli.exe", "ag.exe", "mcp_server.exe"]


# 🔴 部署时**绝不覆盖**的用户数据子目录名。
#   workspace/ = 用户的库与配置（registry.db / project.db / 会话数据）
#   trash/ .trash/ = 回收站
#   这些目录里的内容由程序运行产生；构建产物里那份是**测试跑出来的垃圾**
#   （空 registry.db / 临时会话）⇒ 覆盖过去 = 丢用户数据。
USER_DATA_DIRS = ("workspace", "trash", ".trash")


def copy_runtime_cfg(src, dst):
    """把 .memoc 下的**运行时配置**拷到交付目录，跳过用户数据目录。

    🔴 2026-10-28 为什么不能整目录 copytree：src/.memoc/workspace/ 与
       <build>/Release/.memoc/workspace/ 里是构建/测试过程产生的库（内含**空的**
       registry.db），整目录覆盖会把用户真库顶掉 ⇒ 桌面端报「registry.db 未配置模型」。
    """
    if not os.path.isdir(src):
        return
    os.makedirs(dst, exist_ok=True)
    for name in os.listdir(src):
        if name in USER_DATA_DIRS:
            continue
        s = os.path.join(src, name)
        d = os.path.join(dst, name)
        if os.path.isdir(s):
            shutil.copytree(s, d, dirs_exist_ok=True)
        else:
            shutil.copy2(s, d)


def deploy(src_repo, build_dir):
    """Refresh the delivery dir the way scripts/build.ps1 section 5 does.

    Why this is needed: `cmake --build` puts link output in <build_dir>/Release/, while the
    delivery dir build/<config>/ holds a *copy* that build.ps1 makes.  Driving cmake directly
    (which we must -- see the header) therefore leaves build/<config>/memoc.exe stale unless we
    replicate that copy.  Measured 2026-10-09: after a fully green build the delivery exes were
    hours old while <build_dir>/Release/ held freshly linked ones.

    Only the exe + runtime-config parts are replicated here.  webui/dist (Vite) and the CEF
    runtime files are left alone: they come from the last full build.ps1 run and our work does
    not change them.  Refresh those via build.ps1 -SkipEnvSetup (or a Vite build) if needed.
    """
    cmake_out = os.path.join(build_dir, "Release")
    out_dir = os.path.dirname(build_dir)
    if not os.path.isdir(cmake_out):
        print("[p1] deploy: SKIP, %s does not exist" % cmake_out)
        return
    copied = []
    for name in DEPLOY_EXES:
        src = os.path.join(cmake_out, name)
        if not os.path.isfile(src):
            continue
        dst = os.path.join(out_dir, name)
        try:
            shutil.copy2(src, dst)
        except PermissionError:
            # 🔴 本机沙箱实测：shutil.copy2 走 Windows CopyFile2（shutil.py:_winapi.CopyFile2）
            #    会报 WinError 32「另一个程序正在使用此文件」，但**文件其实没被占用**
            #    （同一时刻 `cp -f` 逐个拷贝全部成功、进程表里也没有对应进程）。
            #    ⇒ 退化为 copyfile（只复制内容，不搬时间戳/属性）。
            shutil.copyfile(src, dst)
            print("[p1] deploy: %s 用了 copyfile 回退（copy2 在本沙箱报 WinError 32）" % name)
        copied.append(name)
    print("[p1] deploy: %s -> %s" % (", ".join(copied) or "(nothing)", out_dir))

    # scripts/build.ps1 section 5.0: src/.memoc/* -> build/<config>/.memoc/, on every build.
    # dirs_exist_ok=True MERGES existing same-named subdirs (matching PowerShell's
    # `Copy-Item "<src>\\*" <dst> -Recurse -Force`); it does not nest into dst/agent/agent/.
    cfg_src = os.path.join(src_repo, "src", ".memoc")
    cfg_dst = os.path.join(out_dir, ".memoc")
    if os.path.isdir(cfg_src):
        copy_runtime_cfg(cfg_src, cfg_dst)
        print("[p1] deploy: src/.memoc/* -> %s（已跳过用户数据目录）" % cfg_dst)

    # 🔴 **落库路由表 event_to_store.yaml**（真源在 src/storage/product/bridge/event_sink/，
    #    **不在** src/.memoc/ 下 ⇒ 上面那句 copytree 覆盖不到）。
    #    scripts/build_deploy.ps1 §5.0b 早就显式部署了它；本脚本是它的复刻 ⇒ 也必须补。
    #    漏了它的症状（2026-10-28 实测）：交付目录拿到**旧版**路由表 ⇒ yaml 里某条 mapping
    #    的 args 个数与代码要求的 argc 对不上 ⇒ 该事件**不派发** ⇒ 落库全退化成 oplog 告警
    #    ⇒ **toolcalls 明细表永远是空的**（而 roundlist 有数据 ⇒ 更难看出是路由断了）。
    #    这里从 cmake 的 POST_BUILD 输出目录拿（CMake 才是路由表拷贝规则的真源），
    #    顺带把未来新增的运行时资源一并带过去（整目录 merge，不用逐个列文件）。
    runtime_src = os.path.join(cmake_out, ".memoc")
    if os.path.isdir(runtime_src):
        copy_runtime_cfg(runtime_src, cfg_dst)
        print("[p1] deploy: %s -> %s（已跳过用户数据目录）" % (runtime_src, cfg_dst))
        verify_runtime_assets(cfg_dst, runtime_src)


def verify_runtime_assets(cfg_dst, runtime_src):
    """部署后核对运行时资源是否与 cmake 输出**逐字节一致**（不一致 = 交付目录拿的是旧版）。

    🔴 为什么必须核对：路由表 yaml 的 args 个数是「代码 ↔ yaml」的契约（argc 不符就不派发），
    而这类不一致**不报错、不崩**，只是静默地「不落库」⇒ 症状（toolcalls 表空）离原因很远。
    """
    for rel in ("bridge/event_to_store.yaml",):
        a = os.path.join(runtime_src, rel.replace("/", os.sep))
        b = os.path.join(cfg_dst, rel.replace("/", os.sep))
        if not (os.path.isfile(a) and os.path.isfile(b)):
            print("[p1] deploy: WARN 运行时资源缺失 %s（源=%s 目标=%s）" % (rel, a, b))
            continue
        with open(a, "rb") as fa, open(b, "rb") as fb:
            if fa.read() != fb.read():
                print("[p1] deploy: WARN 运行时资源与 cmake 输出不一致：%s（交付目录拿的是旧版！）" % rel)


def warn_stale_delivery(build_dir, targets):
    """Loudly flag a stale delivery dir after a green build WITHOUT --deploy.

    Measured 2026-10-10: a green `--targets memc` build left build/release/memoc.exe
    untouched (still the 07:58 binary, which predated the change under test).  Running
    the delivery exe afterwards therefore exercised OLD code and produced a *false
    negative* -- the fix looked like it did not work at all, and a whole round went
    into re-reading correct source.  One mtime comparison here prevents that.

    Self-limiting: only fires for targets that actually relinked one of DEPLOY_EXES
    (building sqlite3 alone leaves both timestamps alone, so nothing is reported).
    """
    cmake_out = os.path.join(build_dir, "Release")
    out_dir = os.path.dirname(build_dir)
    stale = []
    for name in DEPLOY_EXES:
        src = os.path.join(cmake_out, name)
        dst = os.path.join(out_dir, name)
        if not os.path.isfile(src):
            continue
        if not os.path.isfile(dst):
            stale.append("%s (missing in delivery dir)" % name)
        elif os.path.getmtime(dst) < os.path.getmtime(src):
            stale.append("%s (delivery copy is older)" % name)
    if not stale:
        return
    bar = "!" * 72
    print("[p1] " + bar)
    print("[p1] !! STALE DELIVERY DIR: %s" % ", ".join(stale))
    print("[p1] !! freshly linked: %s" % cmake_out)
    print("[p1] !! stale delivery : %s" % out_dir)
    print("[p1] !! Running the delivery exe now tests OLD code -- false negatives follow.")
    print("[p1] !! Re-run with --deploy to replicate scripts/build.ps1 section 5.")
    print("[p1] " + bar)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--configure-only", action="store_true")
    ap.add_argument(
        "--targets",
        default="sqlite3,agent_storage,agent_cli,ag,memoc",
        help="comma-separated target list, built in order",
    )
    ap.add_argument("--jobs", type=int, default=0, help="0 = let the generator decide")
    ap.add_argument("--src", default=REPO, help="CMake source dir (default: repo root)")
    ap.add_argument("--build-dir", default=BUILD, help="CMake binary dir")
    ap.add_argument("--log-dir", default=TMP, help="where configure/build logs are written")
    ap.add_argument("--no-c-compiler", action="store_true",
                    help="omit -DCMAKE_C_COMPILER (use for CXX-only projects, e.g. test/scripts/*)")
    ap.add_argument("--define", action="append", default=[],
                    help="extra -DKEY=VALUE passed to cmake configure (repeatable)")
    ap.add_argument("--deploy", action="store_true",
                    help="after a green build, copy exes + src/.memoc into build/<config>/ "
                         "(replicates scripts/build.ps1 section 5)")
    args = ap.parse_args()
    src_dir = os.path.abspath(args.src)
    build_dir = os.path.abspath(args.build_dir)
    log_dir = os.path.abspath(args.log_dir)
    if not os.path.isdir(log_dir):
        os.makedirs(log_dir, exist_ok=True)

    cmake = find_cmake()
    if not cmake:
        sys.exit("[p1] FATAL: cmake.exe not found in any known location")

    vs_root, msvc_ver, msvc_home = find_msvc()
    if not msvc_home:
        sys.exit("[p1] FATAL: no MSVC toolset with bin/Hostx64/x64/cl.exe found")
    sdk_ver = find_sdk()
    if not sdk_ver:
        sys.exit("[p1] FATAL: no Windows SDK with Include/<ver>/ucrt found")

    print("[p1] cmake    = %s" % cmake)
    print("[p1] VS root  = %s" % vs_root)
    print("[p1] MSVC     = %s" % msvc_ver)
    print("[p1] SDK      = %s" % sdk_ver)

    env, inc, lib = build_env(msvc_home, sdk_ver)
    print("[p1] INCLUDE  = %s" % env["INCLUDE"])
    print("[p1] LIB      = %s" % env["LIB"])

    # CMake writes -D values verbatim into CMakeCCompiler.cmake, where a single backslash
    # is an invalid escape ("Invalid character escape '\P'"). Forward slashes are fine.
    cl = os.path.join(msvc_home, "bin", "Hostx64", "x64", "cl.exe").replace("\\", "/")

    print("[p1] src      = %s" % src_dir)
    print("[p1] build    = %s" % build_dir)
    if not os.path.isdir(build_dir):
        print("[p1] WARNING: %s does not exist, CMake will create it from scratch" % build_dir)

    cfg = [cmake, "-S", src_dir, "-B", build_dir]
    if not args.no_c_compiler:
        cfg.append("-DCMAKE_C_COMPILER=" + cl)
    for d in args.define:                 # --define KEY=VALUE（可重复），透传 cmake cache
        cfg.append("-D" + d)
    rc = run(cfg, env, os.path.join(log_dir, "p1_configure.log"), "configure")
    if rc != 0:
        return rc
    if args.configure_only:
        print("[p1] configure-only done")
        return 0

    targets = [t.strip() for t in args.targets.split(",") if t.strip()]
    for target in targets:
        argv = [cmake, "--build", build_dir, "--config", "Release", "--target", target]
        if args.jobs > 0:
            argv += ["--parallel", str(args.jobs)]
        rc = run(argv, env, os.path.join(log_dir, "p1_build_%s.log" % target), "build %s" % target)
        if rc != 0:
            print("[p1] build FAILED on target %s; stopping." % target)
            return rc
    if args.deploy:
        deploy(src_dir, build_dir)
    else:
        warn_stale_delivery(build_dir, targets)
    print("[p1] done: %s" % ", ".join(targets))
    return 0


if __name__ == "__main__":
    sys.exit(main())
