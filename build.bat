@echo off
rem Tray app (pure C): pip install ziglang, then run this
python -m ziglang cc -target x86_64-windows-gnu -Os -s -municode -Wl,--subsystem,windows src\main.c src\app.rc -o ZenithOverdrive.exe -lshell32 -luser32 -ladvapi32 -ldwmapi
rem The app you open with Ctrl+Alt+O (Tauri): needs Rust and Node
pushd ui && call npm install --no-audit --no-fund && call npx tauri build --no-bundle && popd
copy /y ui\src-tauri\target\release\zenithoverdrive-ui.exe ZenithOverdrive-UI.exe
