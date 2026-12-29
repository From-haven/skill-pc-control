---
name: pc-control
description: Control the local desktop GUI natively using accessibility trees (AT-SPI), Set-of-Mark screenshots, mouse/keyboard injection, clipboard, and window management via the `pc-control` MCP server or CLI. Use when a task requires inspecting or operating desktop applications, native dialogs, browsers, or visual UIs that cannot be handled by shell/API tools alone.
---

# PC Control Skill (`pc-control`)

## When to Use
Use this skill whenever you need to see, inspect, or operate a graphical desktop application, browser UI, native dialog, or background window.

If the `pc-control` MCP server is connected, call its tools directly (`observe`, `click`, `type_text`, etc.). If running in a bash-only agent without MCP, invoke the same tools via CLI: `pc-control <tool> '<json>'`.

## Core Workflow: Inspect -> Act -> Verify

### 1. Preflight (on first failure or setup)
- If any GUI action fails unexpectedly, call `doctor` once to check AT-SPI, window manager, screenshot backend, input driver (`ydotool`/`xdotool`), and permissions.

### 2. Observe Before Acting
- **Never click or type blindly.** Start with `observe` (or `get_ui_tree` when you do not need an image — `get_ui_tree` takes ~10–30ms and costs zero image tokens).
- Use `observe(include_image=true, som=true)` when you need visual layout or when the app has unlabeled icons.
- Use `screenshot_region(x, y, width, height)` to zoom in on small text or dense toolbars instead of requesting a huge full-screen PNG.
- Use `diff_only=true` on subsequent `observe`/`get_ui_tree` calls in long workflows to minimize token usage.

### 3. Target by Accessibility `name` First, `id` Second, Pixel `(x, y)` Last
- **Preferred:** `click(name="Send")` or `type_text(name="Subject", text="Hello")`. Element names remain stable even when dynamic UIs shift.
- **Fallback 1 (Stable ID):** Use `id` when an element has no name or multiple elements share the same name.
- **Fallback 2 (Pixel coordinates):** Only use `x, y` for canvas/WebGL/game/custom-rendered UIs that expose no accessibility elements.

### 4. Background Window Interaction
- You can inspect or operate a window behind the current one **without stealing focus** by passing `window="<class or title>"`:
  - `observe(window="firefox", include_image=false)`
  - `read_ui_text(window="calculator")`
  - `click(name="=", window="calculator", background=true)`
  - `type_text(name="Search", text="query", window="firefox", background=true)`
- If the target requires physical pointer/keyboard events (e.g., `drag`, `right_click`, `double_click`, `press_key`), call `window(action="focus", window="...")` or omit `background=true`.

### 5. Batch Multi-Step Actions for Speed
- When performing predictable consecutive steps (e.g., filling multiple fields, or selecting an option and clicking "Next"), combine them into a single `batch` call with `with_screenshot: true` instead of separate round-trips:
  ```json
  {
    "actions": [
      {"tool": "click", "args": {"x": 125, "y": 351}},
      {"tool": "click", "args": {"x": 1386, "y": 274}}
    ],
    "with_screenshot": true
  }
  ```

### 6. Typing, Unicode & Shortcuts
- Use `type_text(name=..., text=...)` instead of separate click + type calls. It automatically focuses the field and handles Unicode / non-ASCII text safely via clipboard paste (restoring the previous clipboard).
- Only pass `clear=true` when you actually want to overwrite existing content.
- Use `press_key` for shortcuts (`ctrl+c`, `ctrl+l`, `alt+f4`, `enter`) or holding modifiers (`action="down"` / `"up"`).

### 6. Launching & Waiting
- Always launch GUI apps with `window(action="launch_app", command="...")` so they spawn detached and never hang your shell.
- When an app or web page is still loading, use `wait(wait_for_name="...")` to poll until the target element appears instead of guessing coordinates.

### 7. Ground-Truth Verification (No Hallucination)
- `click`, `type_text`, and `press_key` automatically return updated AT-SPI text state and UI diffs.
- **Never claim an action succeeded if the returned diff/state shows no change.** If nothing changed, inspect with `observe` or `read_ui_text` and try an alternative approach (e.g., check window focus, wait for load, or use `background=true` / `with_screenshot=true`).

## Safety & Scope
- Only interact with applications relevant to the user's explicit request.
- Respect `PC_CONTROL_ALLOW_APPS` / `PC_CONTROL_DENY_APPS` policies; if an action is blocked by policy, stop and inform the user rather than trying to work around it.
- Ask the user before performing irreversible actions (sending emails/messages, deleting data, submitting payments, or changing system security settings) unless explicitly instructed.
