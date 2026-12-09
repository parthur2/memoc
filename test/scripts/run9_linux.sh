#!/bin/bash
# run9_linux.sh — single-process + SwiftShader，隔离 IPC，测渲染管线是否输出
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/pgd9_shot.png
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --single-process > /tmp/pgd9.txt 2>&1 &
PG=$!
sleep 20
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd9_shot.png 2>&1 && echo "shot ok"
echo "=== pgd9.txt ==="
tail -20 /tmp/pgd9.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN9_DONE
