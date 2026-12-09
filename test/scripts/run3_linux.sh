#!/bin/bash
# run3_linux.sh — 排查 renderer 崩溃：ldd 缺依赖 + --single-process 捕获 renderer 错误
echo "=== libcef.so 缺失依赖 ==="
ldd ~/procgrouptest/scripts/build-linux/libcef.so 2>&1 | grep -i "not found"
echo "=== ldd 全部 ==="
ldd ~/procgrouptest/scripts/build-linux/libcef.so 2>&1 | wc -l
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --single-process --disable-gpu > /tmp/pgd3.txt 2>&1 &
PG=$!
sleep 14
echo "=== 进程（single-process 应无独立 renderer）==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc|node |child\.js" | grep -v grep | head -15
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd3_shot.png 2>&1 && echo "shot ok"
echo "=== pgd3.txt ==="
cat /tmp/pgd3.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN3_DONE
