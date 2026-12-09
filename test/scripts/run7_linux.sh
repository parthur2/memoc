#!/bin/bash
# run7_linux.sh — single-process 下 renderer 并入主进程，截图确认 HTML 是否渲染
echo "=== webui 文件检查 ==="
ls -la ~/procgrouptest/scripts/build-linux/webui/exec_test.html 2>&1 | head -3
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/pgd7_shot.png
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --single-process > /tmp/pgd7.txt 2>&1 &
PG=$!
sleep 18
echo "=== 进程 ==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep | grep -E "defunct|--type|renderer" | head
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd7_shot.png 2>&1 && echo "shot ok"
echo "=== pgd7.txt ==="
tail -20 /tmp/pgd7.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN7_DONE
