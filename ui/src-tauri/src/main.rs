// ZenithOverdrive's app: pulled up with Ctrl+Alt+O, gone (and using no RAM) the moment you close it.
// It reads and writes the same files the tray app uses and sends it commands over WM_COPYDATA.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]
use std::path::PathBuf;
use std::process::Command;

fn dir() -> PathBuf { std::env::current_exe().ok().and_then(|p| p.parent().map(|p| p.to_path_buf())).unwrap_or_default() }
// Only these files, only next to the app
fn file(name: &str) -> Result<PathBuf, String> {
    match name { "whitelist.txt" | "services.txt" | "settings.ini" | "games.txt" | "status.json" | "dry-run.log" | "crash-core.json" | "crash-ui.json" => Ok(dir().join(name)), _ => Err("Not allowed".into()) }
}
#[tauri::command] fn read(name: String) -> Result<String, String> { std::fs::read_to_string(file(&name)?).or_else(|_| Ok(String::new())) }
#[tauri::command] fn write(name: String, text: String) -> Result<(), String> {
    if name == "status.json" || name == "dry-run.log" { return Err("Not allowed".into()); }
    std::fs::write(file(&name)?, text.replace("\r\n", "\n").replace('\n', "\r\n")).map_err(|e| e.to_string())
}

#[derive(serde::Serialize)] struct Proc { name: String, title: String, mb: u64, path: String, icon: String }
#[tauri::command] fn processes() -> Vec<Proc> {
    use sysinfo::{ProcessRefreshKind, ProcessesToUpdate, System};
    let mut s = System::new(); s.refresh_processes_specifics(ProcessesToUpdate::All, true, ProcessRefreshKind::nothing().with_memory().with_exe(sysinfo::UpdateKind::Always));
    let mut m: std::collections::HashMap<String, Proc> = Default::default();
    for p in s.processes().values() {
        let name = p.name().to_string_lossy().to_string(); if !name.to_lowercase().ends_with(".exe") { continue; }
        let path = p.exe().map(|x| x.to_string_lossy().to_string()).unwrap_or_default();
        if path.to_lowercase().starts_with("c:\\windows") { continue; }
        let e = m.entry(name.to_lowercase()).or_insert_with(|| { let (title, icon) = describe(&path); Proc { name: name.clone(), title, mb: 0, path, icon } });
        e.mb += p.memory() >> 20;
    }
    let mut v: Vec<Proc> = m.into_values().collect(); v.sort_by(|a, b| b.mb.cmp(&a.mb)); v
}

// The app's own name (from its version info) and its icon as a PNG data URL, cached per exe
fn describe(path: &str) -> (String, String) {
    use std::sync::Mutex; static CACHE: Mutex<Option<std::collections::HashMap<String, (String, String)>>> = Mutex::new(None);
    if let Some(v) = CACHE.lock().unwrap().get_or_insert_with(Default::default).get(path) { return v.clone(); }
    let v = (file_title(path).unwrap_or_default(), file_icon(path).unwrap_or_default());
    CACHE.lock().unwrap().as_mut().unwrap().insert(path.to_string(), v.clone()); v
}
#[cfg(windows)] fn wide(s: &str) -> Vec<u16> { s.encode_utf16().chain(Some(0)).collect() }
#[cfg(windows)] fn file_title(path: &str) -> Option<String> {
    use windows_sys::Win32::Storage::FileSystem::{GetFileVersionInfoSizeW, GetFileVersionInfoW, VerQueryValueW};
    unsafe {
        let p = wide(path); let n = GetFileVersionInfoSizeW(p.as_ptr(), std::ptr::null_mut()); if n == 0 { return None; }
        let mut buf = vec![0u8; n as usize]; if GetFileVersionInfoW(p.as_ptr(), 0, n, buf.as_mut_ptr() as _) == 0 { return None; }
        let mut tr: *mut std::ffi::c_void = std::ptr::null_mut(); let mut len = 0u32;
        let mut langs = vec![(0x0409u16, 0x04b0u16)];
        if VerQueryValueW(buf.as_ptr() as _, wide("\\VarFileInfo\\Translation").as_ptr(), &mut tr, &mut len) != 0 && len >= 4 {
            let t = std::slice::from_raw_parts(tr as *const u16, (len / 2) as usize); langs.insert(0, (t[0], t[1]));
        }
        for (l, c) in langs { for key in ["FileDescription", "ProductName"] {
            let q = wide(&format!("\\StringFileInfo\\{:04x}{:04x}\\{}", l, c, key)); let mut v: *mut std::ffi::c_void = std::ptr::null_mut(); let mut vl = 0u32;
            if VerQueryValueW(buf.as_ptr() as _, q.as_ptr(), &mut v, &mut vl) != 0 && vl > 1 {
                let s = String::from_utf16_lossy(std::slice::from_raw_parts(v as *const u16, vl as usize - 1)).trim().to_string();
                // Some apps ship junk in their description (control characters, half-decoded text): skip it
                let clean = !s.is_empty() && s.chars().all(|c| !c.is_control() && c != '\u{FFFD}') && s.chars().filter(|c| c.is_alphanumeric()).count() * 2 >= s.chars().count();
                if clean { return Some(s); }
            } } }
        None
    }
}
#[cfg(windows)] fn file_icon(path: &str) -> Option<String> {
    use windows_sys::Win32::UI::Shell::ExtractIconExW;
    use windows_sys::Win32::UI::WindowsAndMessaging::{DestroyIcon, GetIconInfo, ICONINFO, HICON};
    use windows_sys::Win32::Graphics::Gdi::*;
    use base64::Engine;
    unsafe {
        let p = wide(path); let mut large: HICON = std::ptr::null_mut();
        if ExtractIconExW(p.as_ptr(), 0, &mut large, std::ptr::null_mut(), 1) == 0 || large.is_null() { return None; }
        let mut ii: ICONINFO = std::mem::zeroed(); if GetIconInfo(large, &mut ii) == 0 { DestroyIcon(large); return None; }
        let mut bm: BITMAP = std::mem::zeroed(); GetObjectW(ii.hbmColor as _, std::mem::size_of::<BITMAP>() as i32, &mut bm as *mut _ as _);
        let (w, h) = (bm.bmWidth, bm.bmHeight); let mut out = None;
        if w > 0 && h > 0 && !ii.hbmColor.is_null() {
            let mut bi: BITMAPINFO = std::mem::zeroed();
            bi.bmiHeader = BITMAPINFOHEADER { biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32, biWidth: w, biHeight: -h, biPlanes: 1, biBitCount: 32, biCompression: BI_RGB, ..std::mem::zeroed() };
            let mut px = vec![0u8; (w * h * 4) as usize]; let dc = GetDC(std::ptr::null_mut());
            if GetDIBits(dc, ii.hbmColor, 0, h as u32, px.as_mut_ptr() as _, &mut bi, DIB_RGB_COLORS) != 0 {
                let has_alpha = px.chunks(4).any(|c| c[3] != 0);
                for c in px.chunks_mut(4) { c.swap(0, 2); if !has_alpha { c[3] = 255; } }
                let mut png_buf = Vec::new();
                { let mut e = png::Encoder::new(&mut png_buf, w as u32, h as u32); e.set_color(png::ColorType::Rgba); e.set_depth(png::BitDepth::Eight);
                  if let Ok(mut wr) = e.write_header() { let _ = wr.write_image_data(&px); } }
                out = Some(format!("data:image/png;base64,{}", base64::engine::general_purpose::STANDARD.encode(png_buf)));
            }
            ReleaseDC(std::ptr::null_mut(), dc);
        }
        if !ii.hbmColor.is_null() { DeleteObject(ii.hbmColor as _); } if !ii.hbmMask.is_null() { DeleteObject(ii.hbmMask as _); }
        DestroyIcon(large); out
    }
}
#[cfg(not(windows))] fn file_title(_: &str) -> Option<String> { None }
#[cfg(not(windows))] fn file_icon(_: &str) -> Option<String> { None }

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

// Icon and name for apps that aren't running: find them through Windows' list of installed programs
#[derive(serde::Serialize)] struct Known { name: String, title: String, icon: String }
#[tauri::command] fn app_info(names: Vec<String>) -> Vec<Known> {
    let mut found: std::collections::HashMap<String, String> = Default::default();
    #[cfg(windows)] {
        use winreg::{enums::*, RegKey};
        let roots = [(HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Uninstall"), (HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"), (HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall")];
        let want: Vec<String> = names.iter().map(|n| n.to_lowercase()).collect();
        for (hive, path) in roots {
            let Ok(k) = RegKey::predef(hive).open_subkey(path) else { continue };
            for sub in k.enum_keys().flatten() {
                let Ok(e) = k.open_subkey(&sub) else { continue };
                let mut cands: Vec<PathBuf> = Vec::new();
                if let Ok(i) = e.get_value::<String, _>("DisplayIcon") { cands.push(PathBuf::from(i.split(',').next().unwrap_or("").trim_matches('"'))); }
                if let Ok(l) = e.get_value::<String, _>("InstallLocation") { let l = PathBuf::from(l.trim_matches('"')); for n in &names { cands.push(l.join(n)); } }
                for c in cands { if let Some(f) = c.file_name().map(|f| f.to_string_lossy().to_lowercase()) { if want.contains(&f) && c.exists() { found.entry(f).or_insert(c.to_string_lossy().to_string()); } } }
            }
        }
        // Next to this app (Zenith apps installed side by side) and in the usual per-user install folder
        let local = std::env::var("LOCALAPPDATA").unwrap_or_default();
        for n in &names { let l = n.to_lowercase(); if found.contains_key(&l) { continue; }
            let stem = n.trim_end_matches(".exe").trim_end_matches(".EXE");
            for c in [dir().join(n), PathBuf::from(&local).join("Programs").join(stem).join(n), PathBuf::from(&local).join(stem).join(n)] { if c.exists() { found.insert(l.clone(), c.to_string_lossy().to_string()); break; } }
        }
    }
    names.into_iter().filter_map(|n| { let p = found.get(&n.to_lowercase())?; let (title, icon) = describe(p); Some(Known { name: n, title, icon }) }).collect()
}

// 1 Gaming, 2 Normal, 3 reload settings, 4 Close All, 5 trim RAM, 6 preview (dry run), 7 start with Windows on/off
#[tauri::command] fn send(cmd: u32) -> bool {
    #[cfg(windows)] unsafe {
        use windows_sys::Win32::UI::WindowsAndMessaging::{FindWindowExW, SendMessageW, HWND_MESSAGE, WM_COPYDATA};
        use windows_sys::Win32::System::DataExchange::COPYDATASTRUCT;
        let cls: Vec<u16> = "ZenithOverdrive.Core\0".encode_utf16().collect();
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
        let cls: Vec<u16> = "ZenithOverdrive.Core\0".encode_utf16().collect();
        return !FindWindowExW(HWND_MESSAGE, std::ptr::null_mut(), cls.as_ptr(), std::ptr::null()).is_null();
    }
    #[allow(unreachable_code)] false
}
#[tauri::command] fn start_core() -> bool {
    let exe = dir().join("ZenithOverdrive.exe"); if !exe.exists() { return false; }
    #[cfg(windows)] unsafe {
        use windows_sys::Win32::UI::Shell::ShellExecuteW;
        let p: Vec<u16> = exe.to_string_lossy().encode_utf16().chain(Some(0)).collect();
        let op: Vec<u16> = "runas\0".encode_utf16().collect();   // it needs admin to pause services; ask Windows up front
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
    // Crash reports: a panic here is written next to the app and offered for sending the next time it opens
    let prev = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        let msg = info.payload().downcast_ref::<&str>().map(|s| s.to_string()).or_else(|| info.payload().downcast_ref::<String>().cloned()).unwrap_or_else(|| "panic".into());
        let at = info.location().map(|l| format!("{}:{}", l.file(), l.line())).unwrap_or_default();
        let _ = std::fs::write(dir().join("crash-ui.json"), serde_json::json!({ "message": msg, "at": at, "stack": std::backtrace::Backtrace::force_capture().to_string() }).to_string());
        prev(info);
    }));
    tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, _, _| {
            use tauri::Manager;
            if let Some(w) = app.get_webview_window("main") { let _ = w.unminimize(); let _ = w.show(); let _ = w.set_focus(); }
        }))
        .invoke_handler(tauri::generate_handler![read, write, processes, app_info, services, send, core_running, start_core, startup_on])
        .run(tauri::generate_context!())
        .expect("ZenithOverdrive app failed to start");
}
