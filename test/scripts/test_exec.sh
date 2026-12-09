#!/bin/bash
# test_exec.sh — 验证三个 Linux 长驻执行器协议
cd ~/procgrouptest/scripts/build-linux
printf '{"id":1,"code":"echo bash_hello; x=3; echo sum=$((x+4))"}\n' > /tmp/frame1
printf '{"id":2,"code":"print(1+2)"}\n' > /tmp/frame2
printf '{"id":3,"code":"console.log(1+2)"}\n' > /tmp/frame3
printf '{"id":4,"code":"echo line1; echo line2; echo line3"}\n' > /tmp/frame4
printf '{"id":5,"code":"print(\\"py_long\\"); [print(i) for i in range(3)]"}\n' > /tmp/frame5
echo "=== bash ==="; timeout 3 bash exec_bash.sh < /tmp/frame1
echo "=== python ==="; timeout 3 python3 exec_py.py < /tmp/frame2
echo "=== node ==="; timeout 3 node exec.js < /tmp/frame3
echo "=== bash 长脚本 ==="; timeout 3 bash exec_bash.sh < /tmp/frame4
echo "=== python 长脚本 ==="; timeout 3 python3 exec_py.py < /tmp/frame5
echo TEST_EXEC_DONE
