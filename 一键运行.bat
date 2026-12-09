@echo off
rem Launch via Shell (double-click equivalent). DO NOT start from a terminal:
rem terminal-launched GUI is folded into the terminal's app group (Win11 22H2 verified).
start "" "%~dp0build\release\memoc.exe"
