# pc-control

**Ultra-fast, native C++23 Computer Control MCP Server + CLI + Agent Skill** for **Linux, macOS, and Windows**.

Plug it into **Codex, Claude Code, Cursor, Antigravity, or any MCP / shell-capable AI agent** to give it full, accurate desktop GUI control with minimal token cost and sub-50ms native accessibility queries.

---

## Key Features

- **Single Native Binary (`pc-control`)** — Runs both as an **MCP `stdio` server** (`pc-control mcp`) and as a **CLI** (`pc-control <tool> ...`), with zero Python runtime overhead.
- **18 Atomic MCP Tools** — `observe`, `screenshot`, `screenshot_region`, `get_ui_tree`, `read_ui_text`, `click`, `double_click`, `right_click`, `hover`, `drag`, `scroll`, `type_text`, `press_key`, `clipboard`, `window`, `wait`, `batch`, `doctor`.
- **Accessibility-First + Set-of-Mark (SoM) + Pixel Fallback**:
  - **Linux**: Native `libatspi-2` in-process (warm connection), native `/dev/uinput` `EV_ABS` pixel-perfect pointer & keyboard (immune to GNOME mouse acceleration!), automatic fallback to `ydotool`/`xdotool`, silent GNOME screenshots (`GSettings` RAII guard), Hyprland (incl. Lua API ≥ 0.56), Sway, X11, GNOME Wayland hybrid.
  - **Windows**: Native Win32 `IUIAutomation` COM, GDI `BitBlt` in-memory silent capture, `SendInput` (`MOUSEEVENTF_ABSOLUTE | VIRTUALDESK` + `KEYEVENTF_UNICODE`), Win32 window & clipboard APIs.
  - **macOS**: Native `AXUIElement` Accessibility API, silent `screencapture -x`, `CGEvent` mouse/drag/scroll/Unicode keyboard, `CGWindowList` window management, `pbcopy`/`pbpaste`.
- **Background Window Interaction** — Read or interact with windows behind the active window (`window="...", background=true`) via OS accessibility actions without stealing focus.
- **In-Memory JPEG / Region Zoom / Diff Mode** — Zero temporary PNG clutter on disk; 1920×1080 JPEG screenshots are ~130–200 KB; supports `include_image=false`, `diff_only=true`, and `screenshot_region`.
- **Safety & Audit** — App allowlist/denylist (`PC_CONTROL_ALLOW_APPS`, `PC_CONTROL_DENY_APPS`, or `~/.config/pc-control/policy.json`) + JSONL audit log (`~/.local/share/pc-control/audit.jsonl`).

---

## Installation by OS

### 1. Linux (Ubuntu / Debian)

```bash
# 1. Install build & runtime dependencies
sudo apt update
sudo apt install -y build-essential cmake pkg-config \
  libatspi2.0-dev libdbus-1-dev libglib2.0-dev nlohmann-json3-dev \
  at-spi2-core wl-clipboard xclip xdotool wmctrl

# 2. Enable GNOME accessibility (if on Ubuntu/GNOME)
gsettings set org.gnome.desktop.interface toolkit-accessibility true

# 3. Grant /dev/uinput access for pixel-perfect Wayland input (log out & back in once)
sudo usermod -aG input "$USER"
echo 'KERNEL=="uinput", GROUP="input", MODE="0660"' | sudo tee /etc/udev/rules.d/99-uinput.rules
sudo udevadm control --reload-rules && sudo udevadm trigger

# 4. Build & install binary + SKILL.md
./install.sh
```

### 2. Linux (Arch / CachyOS)

```bash
# 1. Install dependencies
sudo pacman -S --needed base-devel cmake pkgconf at-spi2-core dbus glib2 \
  nlohmann-json wl-clipboard grim xdotool wmctrl

# 2. Grant /dev/uinput access (same udev rule as above)
sudo usermod -aG input "$USER"

# 3. Build & install
./install.sh
```

### 3. macOS (Apple Silicon & Intel)

```bash
# 1. Ensure Xcode Command Line Tools & CMake are installed
xcode-select --install
brew install cmake

# 2. Build & install binary + SKILL.md
./install.sh
```

**Required macOS Permissions** (*System Settings → Privacy & Security*):
1. **Accessibility** — Enable for your terminal / IDE / agent host running `pc-control`.
2. **Screen Recording** — Enable for your terminal / IDE / agent host (captures are silent via `screencapture -x`).

Verify with `pc-control doctor`.

### 4. Windows 10 / 11

**Prerequisites**: [Visual Studio 2022 Build Tools (Desktop development with C++)](https://visualstudio.microsoft.com/downloads/) and [CMake](https://cmake.org/download/) (`winget install Kitware.CMake`).

```powershell
# Run in PowerShell inside the pc-control directory:
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

This compiles `pc-control.exe`, installs it to `%LOCALAPPDATA%\pc-control\`, adds it to your User `PATH`, and installs `SKILL.md` into your agent skill directories.

---

## Connecting to Any AI Agent

`install.sh` / `install.ps1` automatically installs [`skill/SKILL.md`](skill/SKILL.md) into standard agent skill folders (`~/.agents/skills/`, `~/.codex/skills/`, `~/.claude/skills/`, `~/.gemini/config/skills/`).

Then register the MCP server using one of the ready-made templates in [`configs/`](configs/):

| Agent | Config Template | Where to Put It |
|---|---|---|
| **OpenAI Codex** | [`configs/codex.toml`](configs/codex.toml) | `~/.codex/config.toml` |
| **Claude Code** | [`configs/claude_code.json`](configs/claude_code.json) | `~/.claude.json` or `.mcp.json` |
| **Cursor** | [`configs/cursor.json`](configs/cursor.json) | `~/.cursor/mcp.json` |
| **Antigravity** | [`configs/antigravity.json`](configs/antigravity.json) | Antigravity MCP config |

---

## CLI Usage (Bash-Only Agents & Debugging)

```bash
pc-control doctor
pc-control window --action=list
pc-control get_ui_tree --window=firefox
pc-control observe --include_image=false
pc-control screenshot --save_path=/tmp/screen.jpg
pc-control click '{"name":"Send","window":"firefox","background":true}'
pc-control type_text '{"text":"Xin chào Việt Nam","enter":true}'
pc-control drag '{"from_x":200,"from_y":300,"to_x":600,"to_y":300}'
```

---

## Safety & Configuration

| Environment Variable | Description |
|---|---|
| `PC_CONTROL_ALLOW_APPS` | Comma-separated allowlist of app classes/titles (e.g. `firefox,code,calculator`). |
| `PC_CONTROL_DENY_APPS` | Comma-separated denylist — **always wins over allow** (e.g. `keepassxc,bitwarden,1password`). |
| `PC_CONTROL_POLICY_FILE` | Optional JSON policy file (default: `~/.config/pc-control/policy.json`). |
| `PC_CONTROL_AUDIT_LOG` | Path to JSONL audit log (default: `~/.local/share/pc-control/audit.jsonl`). |
| `PC_CONTROL_AUDIT_DISABLE` | Set to `1` to disable audit logging. |
| `PC_CONTROL_SILENT_SCREENSHOT` | Linux GNOME: `1` (default) temporarily mutes shutter sound during portal capture; set `0` to keep sound. |
| `PC_CONTROL_DISABLE_UINPUT` | Linux: set `1` to force `ydotool`/`xdotool` instead of native `/dev/uinput`. |

---

## Project Structure

```text
pc-control/
├── .github/workflows/build.yml   # CI: Linux + macOS + Windows builds
├── CMakeLists.txt                # Cross-platform CMake (auto-fetches nlohmann_json if needed)
├── install.sh                    # Linux / macOS build & installer
├── install.ps1                   # Windows PowerShell build & installer
├── configs/                      # MCP config templates (Codex, Claude Code, Cursor, Antigravity)
├── skill/SKILL.md                # Universal Agent Skill instructions
├── third_party/                  # Vendored stb_image*.h
└── src/
    ├── main.cpp                  # Single binary entrypoint (MCP stdio + CLI)
    ├── mcp/                      # JSON-RPC 2.0 MCP server
    ├── core/                     # Base64, in-memory JPEG/PNG codec, SoM annotator, Safety & Audit
    ├── tools/                    # 17 atomic tools + smart UI settle polling + coord scaling
    └── platform/
        ├── interfaces.h          # 4 OS Adapter Interfaces
        ├── linux/                # libatspi-2, /dev/uinput EV_ABS, D-Bus/Portal/Hypr/Sway/X11
        ├── windows/              # Win32, GDI BitBlt, SendInput, UIAutomation COM
        └── macos/                # CoreGraphics, CGEvent, AXUIElement, screencapture -x
```

## License

MIT — see [`LICENSE`](LICENSE).
