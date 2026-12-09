#!/bin/bash
# run10_linux.sh — 安装 Mesa 软件 Vulkan(lavapipe) + 验证 SwiftShader 渲染
echo "=== 安装 Vulkan 软件驱动 ==="
sudo apt-get install -y mesa-vulkan-drivers libvulkan1 > /tmp/vk_install.txt 2>&1 && echo "vulkan installed" || tail -5 /tmp/vk_install.txt
echo "=== vulkan 可用性 ==="
ls /usr/share/vulkan/icd.d/ 2>/dev/null
grep -rl "lvp\|lavapipe" /usr/share/vulkan/icd.d/ 2>/dev/null | head -3
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/pgd10_shot.png
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc --single-process > /tmp/pgd10.txt 2>&1 &
PG=$!
sleep 20
echo "=== 截图 ==="
DISPLAY=:99 import -window root /tmp/pgd10_shot.png 2>&1 && echo "shot ok"
echo "=== pgd10.txt GL/渲染相关 ==="
grep -iE "vulkan|egl|angle|gl_display|vaapi|error" /tmp/pgd10.txt | head -10
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN10_DONE
