#!/bin/bash
# run6_linux.sh — 用 CEF verbose 日志抓 renderer 退出根因
pkill -f "Xvfb :99" 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
cd ~/procgrouptest/scripts/build-linux
rm -f /tmp/cef6.log
LD_LIBRARY_PATH=. GDK_BACKEND=x11 DISPLAY=:99 ./memoc \
  --disable-gpu --log-file=/tmp/cef6.log --log-severity=verbose > /tmp/pgd6.txt 2>&1 &
PG=$!
sleep 16
echo "=== renderer/gpu 进程 ==="
ps -eo pid,ppid,stat,comm,args | grep -E "memoc" | grep -v grep | grep -E "renderer|gpu|defunct|--type" | head
echo "=== cef6.log 中 renderer 相关 ==="
grep -iE "renderer|utility process|GPU process|mojo|connect|error|fatal|sandbox" /tmp/cef6.log 2>/dev/null | tail -30
echo "=== cef6.log 行数 ==="
wc -l /tmp/cef6.log 2>/dev/null
echo "=== pgd6.txt ==="
tail -15 /tmp/pgd6.txt
echo "=== kill ==="
kill $PG 2>/dev/null; sleep 1; pkill -f memoc 2>/dev/null
echo RUN6_DONE
