#!/bin/bash
# run4_linux.sh — 检查 /dev/shm + SwiftShader 软件渲染下 renderer 是否起
echo "=== /dev/shm ==="
df -h /dev/shm
echo "=== 内存 ==="
free -h | head -2
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc \
  --use-gl=swiftshader --enable-unsafe-swiftshader --disable-gpu --disable-gpu-compositing \
  --enable-logging=stderr > /tmp/pgd4.txt 2>&1 &
PG=$!
sleep 16
echo "=== renderer / gpu 进程 ==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep | grep -E "renderer|gpu|utility|defunct|--type" 
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd4_shot.png 2>&1 && echo "shot ok"
echo "=== pgd4.txt 尾部 ==="
tail -25 /tmp/pgd4.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN4_DONE
