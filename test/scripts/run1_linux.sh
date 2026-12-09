#!/bin/bash
# run1.sh — Xvfb 下运行 memoc，采集进程树
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc > /tmp/pgd_run.txt 2>&1 &
PG=$!
sleep 6
echo "=== 进程树 (PGD 及子进程) ==="
ps -eo pid,ppid,comm,args | grep -E "memoc|node |child\.js|exec\.js|exec_py|exec_bash" | grep -v grep | head -25
echo "=== 停止 PGD pid=$PG ==="
kill $PG 2>/dev/null; sleep 1
pkill -f memoc 2>/dev/null
echo "=== pgd_run.txt ==="
tail -20 /tmp/pgd_run.txt
echo "=== app_log.txt ==="
tail -10 ~/procgrouptest/scripts/build-linux/app_log.txt 2>/dev/null
echo "=== cef_app.log ==="
tail -10 ~/procgrouptest/scripts/build-linux/cef_app.log 2>/dev/null
echo RUN1_DONE
