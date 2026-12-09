#!/bin/bash
# run8_linux.sh — SwiftShader 软件渲染后，多进程运行并截图确认 HTML 渲染
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/pgd8_shot.png
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc > /tmp/pgd8.txt 2>&1 &
PG=$!
sleep 18
echo "=== 进程（renderer?）==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep | grep -E "renderer|gpu|defunct|--type"
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd8_shot.png 2>&1 && echo "shot ok"
echo "=== pgd8.txt 尾部 ==="
tail -18 /tmp/pgd8.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN8_DONE
