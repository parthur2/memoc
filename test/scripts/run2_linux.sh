#!/bin/bash
# run2_linux.sh — 验证 renderer 进程 + 页面加载（headless Xvfb）
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc > /tmp/pgd2.txt 2>&1 &
PG=$!
sleep 14
echo "=== 全部 memoc / renderer / gpu / node 进程 ==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc|node |child\.js" | grep -v grep
echo "=== 截图 (Xvfb root) ==="
DISPLAY=:99 import -window root /tmp/pgd_shot.png 2>&1 && echo "shot ok"
echo "=== pgd2.txt ==="
cat /tmp/pgd2.txt
echo "=== renderer 崩溃残留 ==="
ls -la ~/procgrouptest/scripts/build-linux/cefdata/ 2>/dev/null | head
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1
pkill -f memoc 2>/dev/null
echo RUN2_DONE
