<p align="center"><img src="assets/icon.png" width="128" alt="ZenithOverdrive"></p>

# ZenithOverdrive

A tiny Windows tray app that strips your PC down to what you actually need while gaming, and keeps it that way.

- **Gaming Mode**: force-closes every non-essential app in your session and stops background services (updates, indexing, telemetry, updaters). Anything that tries to come back gets closed again. Apps you launch yourself are left alone.
- **Normal Mode**: hands off. Stopped services are restarted.
- **Close All**: one click back to a clean desktop. Closes every app (whitelist ignored) and minimizes what's left, like a fresh boot.
- Pure C + Win32, no runtime. About **100 KB of RAM** while running.

<p align="center"><img src="docs/images/shot1.jpg" alt="ZenithOverdrive in Normal Mode" width="100%"></p>

<p align="center"><img src="docs/images/shot4.jpg" alt="Apps that stay" width="49%"> <img src="docs/images/shot3.jpg" alt="Games that switch Gaming Mode on" width="49%"></p>

## Usage

1. Download `ZenithOverdrive.exe` and `ZenithOverdrive-UI.exe` from [Releases](../../releases) and put them in the same folder.
2. Run `ZenithOverdrive.exe` (it asks for admin so it can stop background services).
3. Press **Ctrl+Alt+G** or right-click the tray icon to toggle modes.
4. Press **Ctrl+Alt+O** (or double-click the tray icon) to open the settings app: apps that stay, games that switch Gaming Mode on by themselves, services, Zenith apps, shortcuts. It closes completely when you're done, so it uses no memory while you play.

If something crashes, the settings app offers to send an anonymous crash report (the error, the version and your specs; never your files). Choose Ask, Always or Never in Settings > Look.

Green orb = Gaming Mode. Grey orb = Normal Mode.

| File (next to the exe) | Purpose |
|---|---|
| `whitelist.txt` | Apps that survive Gaming Mode. Discord, Spotify and Steam by default. Add your game or launcher here. |
| `services.txt` | Services stopped in Gaming Mode and restarted in Normal Mode. |

### Whitelist rules

- A whitelisted app keeps its own helper processes (same install folder). Anything else it opens, like a browser from a Discord link, still gets closed.
- Game launchers (Steam, Epic, Riot, Battle.net, EA, GOG, Ubisoft) keep everything they launch, so your games are safe.
- `+name.exe` gives any app that launcher treatment.
- `~name.exe` also trims its idle RAM every 30 seconds in Gaming Mode (great for Discord). Never use `~` on a game.

### Extras

- "Start with Windows" in the tray menu registers an admin logon task. It starts a copy in Program Files, so nothing else on your PC can swap the file that gets admin rights. After an update, open ZenithOverdrive once and that copy is renewed.
- `ZenithOverdrive.exe --close-all` runs Close All (handy as a desktop shortcut). Add `--yes` to skip the confirmation.

## Safety

Even with admin rights it will never:

- close anything installed in `C:\Windows` (including driver helpers), anything Windows marks as critical, or anything outside your login session
- stop core services (networking, audio, security, Defender, display, input, anti-cheat), even if you list them
- stop a service that other running services depend on
- change a service's startup type. It only stops services and restarts them later, and it remembers what it stopped so they come back after a crash.

Closed apps are force-killed, so save your work before switching to Gaming Mode or using Close All.

Run `ZenithOverdrive.exe --dry-run` to write `dry-run.log` listing what Gaming Mode would close or stop, without touching anything.

## Building

```
pip install ziglang
build.bat
```

## Credits

Created by glitch: idea, features, design direction and technical direction, including the choice of languages and frameworks. Code written with Claude, an AI by Anthropic.
