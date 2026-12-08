// ZenithOverdrive's app: pulled up with Ctrl+Alt+O, gone (and using no RAM) the moment you close it.
// It reads and writes the same files the tray app uses and sends it commands over WM_COPYDATA.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]
use std::path::PathBuf;
use std::process::Command;

fn dir() -> PathBuf { std::env::current_exe().ok().and_then(|p| p.parent().map(|p| p.to_path_buf())).unwrap_or_default() }
// Only these files, only next to the app
fn file(name: &str) -> Result<PathBuf, String> {
    match name { "whitelist.txt" | "services.txt" | "settings.ini" | "games.txt" | "status.json" | "dry-run.log" => Ok(dir().join(name)), _ => Err("Not allowed".into()) }
}
#[tauri::command] fn read(name: String) -> Result<String, String> { std::fs::read_to_string(file(&name)?).or_else(|_| Ok(String::new())) }
#[tauri::command] fn write(name: String, text: String) -> Result<(), String> {
    if name == "status.json" || name == "dry-run.log" { return Err("Not allowed".into()); }
    std::fs::write(file(&name)?, text.replace("\r\n", "\n").replace('\n', "\r\n")).map_err(|e| e.to_string())
}

#[derive(serde::Serialize)] struct Proc { name: String, mb: u64, path: String }
#[tauri::command] fn processes() -> Vec<Proc> {
    use sysinfo::{ProcessRefreshKind, ProcessesToUpdate, System};
    let mut s = System::new(); s.refresh_processes_specifics(ProcessesToUpdate::All, true, ProcessRefreshKind::nothing().with_memory().with_exe(sysinfo::UpdateKind::Always));
    let mut m: std::collections::HashMap<String, Proc> = Default::default();
    for p in s.processes().values() {
        let name = p.name().to_string_lossy().to_string(); if !name.to_lowercase().ends_with(".exe") { continue; }
        let path = p.exe().map(|x| x.to_string_lossy().to_string()).unwrap_or_default();
        if path.to_lowercase().starts_with("c:\\windows") { continue; }
        let e = m.entry(name.to_lowercase()).or_insert(Proc { name: name.clone(), mb: 0, path });
        e.mb += p.memory() >> 20;
    }
    let mut v: Vec<Proc> = m.into_values().collect(); v.sort_by(|a, b| b.mb.cmp(&a.mb)); v
}

#[derive(serde::Serialize)] struct Svc { name: String, display: String, running: bool }
#[tauri::command] fn services() -> Vec<Svc> {
    #[cfg(windows)] use std::os::windows::process::CommandExt;
    let mut c = Command::new("sc.exe"); c.args(["query", "type=", "service", "state=", "all"]);
    #[cfg(windows)] c.creation_flags(0x08000000);
    let out = c.output().map(|o| String::from_utf8_lossy(&o.stdout).to_string()).unwrap_or_default();
    let mut v = Vec::new(); let (mut name, mut display) = (String::new(), String::new());
    for l in out.lines() {
        let l = l.trim();
        if let Some(x) = l.strip_prefix("SERVICE_NAME:") { name = x.trim().into(); }
        else if let Some(x) = l.strip_prefix("DISPLAY_NAME:") { display = x.trim().into(); }
        else if l.starts_with("STATE") { v.push(Svc { name: std::mem::take(&mut name), display: std::mem::take(&mut display), running: l.contains("RUNNING") }); }
    }
    v.sort_by(|a, b| a.display.to_lowercase().cmp(&b.display.to_lowercase())); v
}

// 1 Gaming, 2 Normal, 3 reload settings, 4 Close All, 5 trim RAM, 6 preview (dry run), 7 start with Windows on/off
#[tauri::command] fn send(cmd: u32) -> bool {
    #[cfg(windows)] unsafe {
        use windows_sys::Win32::UI::WindowsAndMessaging::{FindWindowExW, SendMessageW, HWND_MESSAGE, WM_COPYDATA};
        use windows_sys::Win32::System::DataExchange::COPYDATASTRUCT;
        let cls: Vec<u16> = "ZenithOverdrive\0".encode_utf16().collect();
        let h = FindWindowExW(HWND_MESSAGE, std::ptr::null_mut(), cls.as_ptr(), std::ptr::null());
        if h.is_null() { return false; }
        let cd = COPYDATASTRUCT { dwData: cmd as usize, cbData: 0, lpData: std::ptr::null_mut() };
        SendMessageW(h, WM_COPYDATA, 0, &cd as *const _ as isize);
        return true;
    }
    #[allow(unreachable_code)] false
}
#[tauri::command] fn core_running() -> bool {
    #[cfg(windows)] unsafe {
        use windows_sys::Win32::UI::WindowsAndMessaging::{FindWindowExW, HWND_MESSAGE};
        let cls: Vec<u16> = "ZenithOverdrive\0".encode_utf16().collect();
        return !FindWindowExW(HWND_MESSAGE, std::ptr::null_mut(), cls.as_ptr(), std::ptr::null()).is_null();
    }
    #[allow(unreachable_code)] false
}
#[tauri::command] fn start_core() -> bool {
    let exe = dir().join("ZenithOverdrive.exe"); if !exe.exists() { return false; }
    #[cfg(windows)] unsafe {
        use windows_sys::Win32::UI::Shell::ShellExecuteW;
        let p: Vec<u16> = exe.to_string_lossy().encode_utf16().chain(Some(0)).collect();
        let op: Vec<u16> = "open\0".encode_utf16().collect();
        return ShellExecuteW(std::ptr::null_mut(), op.as_ptr(), p.as_ptr(), std::ptr::null(), std::ptr::null(), 1) as isize > 32;
    }
    #[allow(unreachable_code)] false
}
#[tauri::command] fn startup_on() -> bool {
    #[cfg(windows)] use std::os::windows::process::CommandExt;
    let mut c = Command::new("schtasks.exe"); c.args(["/query", "/tn", "ZenithOverdrive"]);
    #[cfg(windows)] c.creation_flags(0x08000000);
    c.output().map(|o| o.status.success()).unwrap_or(false)
}

fn main() {
    tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, _, _| {
            use tauri::Manager;
            if let Some(w) = app.get_webview_window("main") { let _ = w.unminimize(); let _ = w.show(); let _ = w.set_focus(); }
        }))
        .invoke_handler(tauri::generate_handler![read, write, processes, services, send, core_running, start_core, startup_on])
        .run(tauri::generate_context!())
        .expect("ZenithOverdrive app failed to start");
}
