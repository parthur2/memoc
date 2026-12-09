#!/usr/bin/env bash
# scripts/build.sh —— Linux 构建入口（唯一）。对应 Windows 的 scripts/build.ps1。
# 只做四件事：前端 dist → cmake configure → 编译 → 部署到交付目录（含 CEF 运行时资源）。
#
# 目录契约（与 Windows build/<config> 同构）：
#   build/linux/<config>/cmake/   构建树（可整目录删掉重配）
#   build/linux/<config>/         交付目录（拷走即可运行）
#
# 用法：
#   scripts/build.sh                    # Release：前端 + 编译 memoc + 部署
#   scripts/build.sh -c Debug           # Debug
#   scripts/build.sh -t ag              # 只 ag + agent_cli
#   scripts/build.sh -t all             # memoc + ag + agent_cli
#   scripts/build.sh --no-web           # 跳过 Vite（复用已有 webui/dist）
#   scripts/build.sh --no-deploy        # 只编译不部署
#   scripts/build.sh -C                 # 清构建树重配
#   scripts/build.sh --cef-dir <目录>   # 显式指定 CEF Linux 二进制根目录
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONFIG="Release"
TARGET="memoc"
DO_WEB=1
DO_DEPLOY=1
CLEAN=0
CEF_ARG=""

while [ $# -gt 0 ]; do
    case "$1" in
        -c|--config)   CONFIG="$2"; shift 2 ;;
        -t|--target)   TARGET="$2"; shift 2 ;;
        --cef-dir)     CEF_ARG="$2"; shift 2 ;;
        --no-web)      DO_WEB=0; shift ;;
        --no-deploy)   DO_DEPLOY=0; shift ;;
        -C|--clean)    CLEAN=1; shift ;;
        -h|--help)     sed -n '2,20p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "[FAIL] 未知参数：$1（-h 看用法）" >&2; exit 2 ;;
    esac
done

case "$CONFIG" in
    Release|Debug) ;;
    *) echo "[FAIL] -c 只能是 Release / Debug，收到：$CONFIG" >&2; exit 2 ;;
esac
case "$TARGET" in
    memoc|ag|all) ;;
    *) echo "[FAIL] -t 只能是 memoc / ag / all，收到：$TARGET" >&2; exit 2 ;;
esac

OUT="$ROOT/build/linux/$CONFIG"
TREE="$OUT/cmake"

# ---------------------------------------------------------------- CEF 根目录
# 探测顺序 = 显式参数 > 环境变量 > 上一次 configure 记下的缓存 > 仓库根 .cef-linux > $HOME/cef。
# 找不到就把「该改哪一格」写清楚，不猜。
resolve_cef() {
    local cand=""
    for c in "$CEF_ARG" "${CEF_DIR_LINUX:-}" \
             "$( [ -d "$ROOT/.cef-linux" ] && echo "$ROOT/.cef-linux" )" \
             $(ls -d "$HOME"/cef/cef_binary_*_linux64 2>/dev/null | sort -r) \
             "$HOME/cef"; do
        [ -n "$c" ] || continue
        if [ -f "$c/Release/libcef.so" ] && [ -f "$c/build/libcef_dll_wrapper/libcef_dll_wrapper.a" ]; then
            cand="$c"; break
        fi
    done
    if [ -z "$cand" ]; then
        cat >&2 <<EOF
[FAIL] 找不到 CEF Linux 二进制目录（需要同时有 Release/libcef.so 与
       build/libcef_dll_wrapper/libcef_dll_wrapper.a）。
该改哪一格（任选其一）：
  1. scripts/build.sh --cef-dir /path/to/cef_binary_*_linux64
  2. export CEF_DIR_LINUX=/path/to/cef_binary_*_linux64
  3. 在仓库根建软链：ln -s /path/to/cef_binary_*_linux64 .cef-linux
  4. 放到 \$HOME/cef/ 下（脚本会自动找 cef_binary_*_linux64）
版本要匹配 include/cef_version.h 的 CEF_VERSION。
EOF
        exit 1
    fi
    echo "$cand"
}

CEF_ROOT_DIR="$(resolve_cef)"
echo "[CEF] $CEF_ROOT_DIR"

# ---------------------------------------------------------------- ① 前端
if [ "$DO_WEB" = "1" ]; then
    if command -v npm >/dev/null 2>&1; then
        echo "[web] 构建 webui/dist"
        ( cd "$ROOT/webui" && npm install --no-audit --no-fund >/dev/null && npm run build )
    else
        echo "[web] [WARN] 找不到 npm ⇒ 跳过 Vite，复用已有 webui/dist" >&2
        DO_WEB=0
    fi
fi
if [ ! -f "$ROOT/webui/dist/index.html" ]; then
    echo "[FAIL] 没有 webui/dist/index.html：先装 npm 并跑一次 scripts/build.sh（不带 --no-web）" >&2
    exit 1
fi

# ---------------------------------------------------------------- ② configure
if [ "$CLEAN" = "1" ] && [ -d "$TREE" ]; then
    echo "[cfg] 清构建树 $TREE"
    rm -rf "$TREE"
fi
mkdir -p "$TREE"
if [ ! -f "$TREE/CMakeCache.txt" ]; then
    echo "[cfg] cmake configure -> $TREE"
    # 缓存变量名是 CEF_DIR（见 cmake/memoc_platform.cmake），不是 CEF_DIR_LINUX。
    cmake -S "$ROOT" -B "$TREE" -G Ninja \
          -DCMAKE_BUILD_TYPE="$CONFIG" \
          -DCEF_DIR="$CEF_ROOT_DIR"
fi

# ---------------------------------------------------------------- ③ 编译
case "$TARGET" in
    memoc) TARGETS="memoc" ;;
    ag)    TARGETS="ag agent_cli" ;;
    all)   TARGETS="memoc ag agent_cli" ;;
esac
JOBS="$(nproc 2>/dev/null || echo 4)"
for t in $TARGETS; do
    echo "[build] target=$t config=$CONFIG jobs=$JOBS"
    cmake --build "$TREE" --target "$t" -j "$JOBS"
done

[ "$DO_DEPLOY" = "1" ] || { echo "[ok] 编译完成（--no-deploy 未部署）"; exit 0; }

# ---------------------------------------------------------------- ④ 部署
# 拷完即校验（比 SHA256）——与 Windows build_deploy.ps1 的 Copy-Verified 同一口径：
# 部署没生效时报 [FAIL]，不报 [ok]。
deploy_file() {
    local src="$1" dst="$2"
    cp -f "$src" "$dst"
    local a b
    a="$(sha256sum "$src" | cut -d' ' -f1)"
    b="$(sha256sum "$dst" | cut -d' ' -f1)"
    if [ "$a" != "$b" ]; then
        echo "[FAIL] 部署校验不一致：$dst" >&2
        exit 1
    fi
}

mkdir -p "$OUT"
for t in $TARGETS; do
    if [ -f "$TREE/$t" ]; then
        deploy_file "$TREE/$t" "$OUT/$t"
        chmod +x "$OUT/$t"
        echo "[deploy] $t -> $OUT/$t ($(stat -c%s "$OUT/$t") 字节)"
    fi
done

# CEF 运行时与前端只有主程序用得到；-t ag 跳过，避免给 CLI 交付目录塞 1.4G 的 libcef.so。
if [ "$TARGET" != "ag" ]; then
    # rpath=$ORIGIN ⇒ 动态库必须与可执行文件同目录；资源目录 = 同目录 + locales/。
    for f in libcef.so chrome-sandbox libvk_swiftshader.so libvulkan.so.1 \
             vk_swiftshader_icd.json v8_context_snapshot.bin; do
        [ -f "$CEF_ROOT_DIR/Release/$f" ] || continue
        cp -f "$CEF_ROOT_DIR/Release/$f" "$OUT/$f"
    done
    chmod +x "$OUT/chrome-sandbox" 2>/dev/null || true
    cp -f "$CEF_ROOT_DIR/Resources/icudtl.dat" "$OUT/"
    for p in "$CEF_ROOT_DIR"/Resources/*.pak; do
        [ -f "$p" ] && cp -f "$p" "$OUT/"
    done
    rm -rf "$OUT/locales"
    cp -r "$CEF_ROOT_DIR/Resources/locales" "$OUT/locales"
    echo "[deploy] CEF 运行时资源 -> $OUT（locales $(ls "$OUT/locales" | wc -l) 份）"

    rm -rf "$OUT/dist"
    cp -r "$ROOT/webui/dist" "$OUT/dist"
    [ -f "$OUT/dist/index.html" ] || { echo "[FAIL] 部署后 $OUT/dist/index.html 不存在" >&2; exit 1; }
    echo "[deploy] dist -> $OUT/dist"
fi

# 运行时配置真源 = src/.memoc（与 Windows build_deploy.ps1 §5.0 同一真源）
mkdir -p "$OUT/.memoc/agent" "$OUT/.memoc/bridge"
cp -r "$ROOT/src/.memoc/." "$OUT/.memoc/"
for stale in config.yaml config.tui.yaml config.ui.yaml settings.json; do
    rm -f "$OUT/.memoc/$stale"
done
for y in "$ROOT"/src/.memoc/agent/*.yaml; do
    deploy_file "$y" "$OUT/.memoc/agent/$(basename "$y")"
done
deploy_file "$ROOT/src/storage/product/bridge/event_sink/event_to_store.yaml" \
            "$OUT/.memoc/bridge/event_to_store.yaml"
echo "[deploy] .memoc -> $OUT/.memoc（agent yaml $(ls "$OUT/.memoc/agent" | wc -l) 份）"

echo "[ok] 交付目录：$OUT"
ls -l "$OUT" | sed -n '1,12p'