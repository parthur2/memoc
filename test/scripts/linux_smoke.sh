#!/bin/bash
# linux_smoke.sh —— Linux 真机冒烟：交付目录起真程序，验「窗口已 map + 界面真的渲染出来」。
# 空白窗也活着，所以判据是像素多样性（+ 有 node/ws 时再读 CDP 的 DOM 真状态）。
# 用法：test/scripts/linux_smoke.sh [交付目录]（默认 build/linux/Release）
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
STAGE="${1:-$ROOT/build/linux/Release}"
DISP="${SMOKE_DISPLAY:-:99}"
SHOT="${SMOKE_SHOT:-/tmp/linux_smoke_root.png}"
WAIT="${SMOKE_WAIT:-18}"

fail() { echo "[FAIL] $*"; exit 1; }

[ -x "$STAGE/memoc" ] || fail "$STAGE/memoc 不存在或不可执行：先跑 scripts/build.sh"
[ -f "$STAGE/dist/index.html" ] || fail "$STAGE/dist/index.html 缺失：先跑 scripts/build.sh（不带 --no-web）"
command -v Xvfb >/dev/null 2>&1 || fail "找不到 Xvfb：apt install xvfb"

pkill -f "Xvfb $DISP" >/dev/null 2>&1
rm -f "$STAGE/run.log"
Xvfb "$DISP" -screen 0 1600x1000x24 -nolisten tcp >/tmp/linux_smoke_xvfb.log 2>&1 &
XPID=$!
sleep 2

cd "$STAGE" || fail "进不去 $STAGE"
export DISPLAY="$DISP" LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11
./memoc > "$STAGE/run.log" 2>&1 &
MPID=$!
sleep "$WAIT"

kill -0 $MPID >/dev/null 2>&1 && echo "[ok] 进程存活 pid=$MPID" || { tail -20 "$STAGE/run.log"; fail "进程已退出"; }

WIN=$(xwininfo -root -tree 2>/dev/null | grep -a '"memoc"' | grep -av ' 10x10' | head -1)
[ -n "$WIN" ] && echo "[ok] 窗口已 map：$WIN" || fail "窗口树里没有 memoc 主窗"

if command -v import >/dev/null 2>&1; then
    import -window root "$SHOT" >/dev/null 2>&1
    convert "$SHOT" -crop 900x700+0+0 +repage /tmp/linux_smoke_win.png >/dev/null 2>&1
    COLORS=$(convert /tmp/linux_smoke_win.png -format '%k' info: 2>/dev/null)
    STDDEV=$(convert /tmp/linux_smoke_win.png -format '%[fx:standard_deviation]' info: 2>/dev/null)
    echo "[info] colors=$COLORS stddev=$STDDEV（空白窗恒为 1 色 / stddev≈0）"
    awk -v c="$COLORS" 'BEGIN{ exit (c+0 > 32 ? 0 : 1) }' \
        || fail "界面像空白窗（colors=$COLORS）：查 24 位 X visual 与 CefDoWork 定时器（见 scripts/build.md §七）"
else
    echo "[warn] 没有 imagemagick（import/convert）⇒ 跳过像素判据"
fi

if command -v node >/dev/null 2>&1 && [ -f "$HERE/cdp_page_probe.mjs" ]; then
    node "$HERE/cdp_page_probe.mjs" 2>&1 | sed -n '1,12p'
fi

grep -aq 'FATAL' "$STAGE/run.log" && { tail -20 "$STAGE/run.log"; fail "run.log 里有 FATAL"; }
echo "[ok] 无 FATAL"

kill $MPID >/dev/null 2>&1
sleep 1
kill -9 $MPID >/dev/null 2>&1
kill $XPID >/dev/null 2>&1
echo "[ok] Linux 冒烟通过（截图 /tmp/linux_smoke_win.png）"
exit 0