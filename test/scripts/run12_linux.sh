#!/bin/bash
# run12_linux.sh — Mesa llvmpipe 软件 GL + single-process 渲染测试
echo "=== llvmpipe 可用性 ==="
ldconfig -p | grep -iE "llvmpipe|libGL.so.1|libEGL" | head -5
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/pgd12_shot.png
PROC_SOFTWARE_RENDER=1 LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --single-process > /tmp/pgd12.txt 2>&1 &
PG=$!
sleep 20
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd12_shot.png 2>&1 && echo "shot ok"
echo "=== pgd12.txt GL 相关 ==="
grep -iE "vulkan|egl|angle|gl_display|llvmpipe|swrast|error" /tmp/pgd12.txt | head -8
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN12_DONE
