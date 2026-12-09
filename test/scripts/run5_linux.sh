#!/bin/bash
# run5_linux.sh — 加轻量 WM(openbox) 模拟真实桌面，验证 renderer 是否起来并渲染
echo "=== 安装 openbox ==="
sudo apt-get install -y openbox >/tmp/ob_install.txt 2>&1 && echo "openbox installed" || tail -3 /tmp/ob_install.txt
pkill -f "Xvfb :99" 2>/dev/null; pkill -f openbox 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
DISPLAY=:99 openbox >/tmp/ob.txt 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --disable-gpu --disable-gpu-compositing > /tmp/pgd5.txt 2>&1 &
PG=$!
sleep 15
echo "=== 进程（关键看 renderer）==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep | grep -E "renderer|gpu|utility|defunct|--type"
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd5_shot.png 2>&1 && echo "shot ok"
echo "=== pgd5.txt 尾部 ==="
tail -18 /tmp/pgd5.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN5_DONE
