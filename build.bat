@echo off
rem Rebuild: pip install ziglang, then run this
python -m ziglang cc -target x86_64-windows-gnu -Os -s -municode -Wl,--subsystem,windows src\main.c src\app.rc -o ZenithOverdrive.exe -lshell32 -luser32 -ladvapi32 -ldwmapi
