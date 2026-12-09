#!/bin/bash
# run_desktop.sh — 桌面 Linux 机器上排查 memoc 白屏
# 用法: bash run_desktop.sh  （在 build-linux 目录内运行）
set -u
cd "$(dirname "$0")"
echo "=== 1. node 是否存在 ==="
which node && node --version || echo "!! node 缺失（worker 执行器无法启动）"
echo "=== 2. libcef.so 缺失依赖 ==="
ldd ./libcef.so 2>&1 | grep "not found" || echo "依赖完整"
echo "=== 3. 关键资源检查 ==="
for f in libcef.so chrome_100_percent.pak chrome_200_percent.pak icudtl.dat resources.pak v8_context_snapshot.bin locales webui/exec_test.html exec.js exec_py.py exec_bash.sh; do
  [ -e "$f" ] && echo "OK  $f" || echo "缺失 $f"
done
echo "=== 4. 启动程序（15s）==="
pkill -f memoc 2>/dev/null; sleep 1
LD_LIBRARY_PATH=. GDK_BACKEND=x11 ./memoc > run_desktop_out.txt 2>&1 &
PID=$!
echo "主进程 PID=$PID"
sleep 15
echo "=== 5. 进程树（关键看 --type=renderer）==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep
echo "=== 6. process.log 尾部 ==="
cat process.log 2>/dev/null | tail -25 || echo "无 process.log"
echo "=== 7. 运行输出 run_desktop_out.txt 尾部 ==="
tail -25 run_desktop_out.txt
echo "=== 8. 截图（若有桌面 DISPLAY）==="
import -window root /tmp/pgd_desktop.png 2>&1 && echo "截图已存 /tmp/pgd_desktop.png" || echo "无法截图（非桌面会话？）"
pkill -f memoc 2>/dev/null
echo "=== 完成：把以上输出发回即可 ==="
