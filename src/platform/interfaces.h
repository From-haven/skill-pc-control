#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pc {

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool valid() const { return w > 0 && h > 0; }
};

struct MonitorInfo {
    std::string name;
    int physical_w = 0;
    int physical_h = 0;
    int logical_w = 0;
    int logical_h = 0;
    int x = 0;
    int y = 0;
    double scale = 1.0;
    bool focused = false;
};

struct WindowInfo {
    std::string id;            // backend-specific handle (hypr addr, sway con_id, X11 wid, atspi path)
    std::string app_class;     // window class / app_id / atspi app name
    std::string title;
    int pid = 0;
    Rect rect;
    bool focused = false;
    bool origin_known = false; // false on pure GNOME-Wayland where client coords are window-relative
    std::string backend;       // "hypr", "sway", "x11", "atspi"
};

struct UiElement {
    int id = 0;                // stable per-window ID
    std::string role;
    std::string name;          // raw accessibility name
    std::string label;         // disambiguated display label
    std::string path;          // stable tree path ("0/2/1") for direct AT-SPI re-lookup
    bool enabled = true;
    bool is_input = false;
    std::string value;         // current text value for inputs
    bool has_coords = false;
    int cx = 0;                // center X (logical screen coords)
    int cy = 0;                // center Y (logical screen coords)
    Rect bbox;                 // logical bounding box
};

struct UiTextItem {
    std::string role;
    std::string text;
};

struct UiSnapshot {
    bool ok = false;
    std::string error;
    std::string backend;
    bool coords_ok = false;
    WindowInfo window;
    std::vector<UiElement> elements;
    std::vector<UiTextItem> texts;
};

struct RawImage {
    int width = 0;
    int height = 0;
    int channels = 3; // RGB
    std::vector<uint8_t> pixels;
    bool empty() const { return pixels.empty() || width <= 0 || height <= 0; }
};

struct ActionResult {
    bool ok = false;
    std::string message;
    std::string error;
};

// ── 1. Window Manager Adapter ─────────────────────────────────────────
class IWindowManager {
public:
    virtual ~IWindowManager() = default;
    virtual std::string backendName() const = 0;
    virtual std::vector<WindowInfo> listWindows() = 0;
    virtual std::optional<WindowInfo> activeWindow() = 0;
    virtual std::optional<WindowInfo> findWindow(const std::string& match) = 0;
    virtual ActionResult focusWindow(const std::string& match) = 0;
    virtual ActionResult closeWindow(const std::string& match) = 0;
    virtual ActionResult moveResizeWindow(const std::string& match,
                                          std::optional<int> x, std::optional<int> y,
                                          std::optional<int> w, std::optional<int> h) = 0;
    virtual ActionResult setWindowState(const std::string& match, const std::string& state) = 0; // maximize|minimize|restore
    virtual ActionResult launchApp(const std::string& command) = 0;
    virtual std::vector<MonitorInfo> monitors() = 0;
    virtual std::optional<MonitorInfo> primaryMonitor() = 0;
};

// ── 2. Screen Capture Adapter ─────────────────────────────────────────
class IScreenCapture {
public:
    virtual ~IScreenCapture() = default;
    virtual std::string lastBackend() const = 0;
    virtual std::optional<RawImage> captureFull(std::string& error_out) = 0;
    virtual std::string diagnose() = 0;
};

// ── 3. Accessibility Tree Adapter ─────────────────────────────────────
class IAccessibilityTree {
public:
    virtual ~IAccessibilityTree() = default;
    virtual bool isAvailable() const = 0;
    virtual UiSnapshot refresh(const std::string& window_match = "") = 0;
    virtual const UiSnapshot& lastSnapshot() const = 0;
    virtual std::optional<UiElement> byId(int id) const = 0;
    virtual std::optional<UiElement> byName(const std::string& name,
                                            const std::vector<std::string>& preferred_roles,
                                            std::vector<std::string>* ambiguous_out = nullptr) const = 0;
    virtual std::optional<std::string> readText(const std::string& window_match = "") = 0;
    virtual bool grabFocus(const UiElement& el, const std::string& window_match = "") = 0;
    virtual ActionResult clickElement(const UiElement& el, const std::string& window_match = "") = 0;
    virtual ActionResult setText(const UiElement& el, const std::string& text,
                                 bool clear, const std::string& window_match = "") = 0;
    virtual std::string renderList(bool diff_only = false) const = 0;
    virtual std::string renderState() const = 0;
    virtual std::string renderChanges() const = 0;
    virtual std::string diagnose() = 0;
    virtual void pumpEvents() {}
};

// ── 4. Input & Clipboard Driver Adapter ───────────────────────────────
class IInputDriver {
public:
    virtual ~IInputDriver() = default;
    virtual std::string backendName() const = 0;
    virtual std::string diagnosis() const = 0;
    virtual bool isAvailable() const = 0;

    virtual ActionResult move(int x, int y) = 0;
    virtual ActionResult click(const std::string& button, int count,
                               std::optional<int> x, std::optional<int> y) = 0;
    virtual ActionResult mouseDown(const std::string& button,
                                   std::optional<int> x, std::optional<int> y) = 0;
    virtual ActionResult mouseUp(const std::string& button,
                                 std::optional<int> x, std::optional<int> y) = 0;
    virtual ActionResult drag(int from_x, int from_y, int to_x, int to_y,
                              const std::string& button, int steps) = 0;
    virtual ActionResult scroll(int dx, int dy,
                                std::optional<int> x, std::optional<int> y) = 0;
    virtual ActionResult typeText(const std::string& text, bool prefer_clipboard = false) = 0;
    virtual ActionResult pressKey(const std::string& keys, const std::string& action) = 0; // press|down|up
    virtual std::optional<std::string> getClipboard(std::string& error_out) = 0;
    virtual ActionResult setClipboard(const std::string& text) = 0;
};

struct PlatformBundle {
    std::unique_ptr<IWindowManager> wm;
    std::unique_ptr<IScreenCapture> screen;
    std::unique_ptr<IAccessibilityTree> a11y;
    std::unique_ptr<IInputDriver> input;
};

PlatformBundle createPlatform();

} // namespace pc
