#include "tools/computer_controller.h"
#include "core/base64.h"
#include "core/image_codec.h"
#include "core/som_annotator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <thread>

using json = nlohmann::json;

namespace pc {
namespace {

const std::vector<std::string> kInputRoles = {
    "entry", "combo box", "password text", "text", "spin button",
    "paragraph", "document frame", "document web"
};

const std::vector<std::string> kClickRoles = {
    "push button", "button", "toggle button", "link", "menu item",
    "check box", "radio button", "page tab", "list item", "icon"
};

json propStr(const std::string& desc) {
    return {{"type", "string"}, {"description", desc}};
}
json propInt(const std::string& desc) {
    return {{"type", "integer"}, {"description", desc}};
}
json propBool(const std::string& desc) {
    return {{"type", "boolean"}, {"description", desc}};
}

json makeTool(const std::string& name, const std::string& desc,
              const json& props, const std::vector<std::string>& required = {}) {
    json schema = {
        {"type", "object"},
        {"properties", props}
    };
    if (!required.empty()) schema["required"] = required;
    return {
        {"name", name},
        {"description", desc},
        {"inputSchema", schema}
    };
}

} // namespace

ComputerController::ComputerController() : plat_(createPlatform()) {}

json ComputerController::listToolsSchema() const {
    return json::array({
        makeTool("observe",
                 "Capture current desktop/window state: accessibility UI tree, ground-truth text, diff since last call, and optional Set-of-Mark annotated JPEG screenshot. Supports targeting background windows via 'window'.",
                 {
                     {"window", propStr("Optional window class or title to inspect (works on background windows without stealing focus).")},
                     {"include_image", propBool("Include screenshot image (default: true). Set false for fast text-only observation.")},
                     {"som", propBool("Draw Set-of-Mark numbered bounding boxes on screenshot when coordinates are available (default: true).")},
                     {"diff_only", propBool("Only list newly appeared UI elements since last observation (default: false).")},
                     {"max_width", propInt("Max image width in pixels (default: 1280).")},
                     {"quality", propInt("JPEG quality 10-100 (default: 82).")},
                     {"format", propStr("Image format: 'jpeg' (default, smallest) or 'png'.")}
                 }),
        makeTool("screenshot",
                 "Capture a screenshot of the full screen or a specific window (in-memory JPEG/PNG).",
                 {
                     {"window", propStr("Optional window class/title to crop to (when window coordinates are known).")},
                     {"max_width", propInt("Max width in pixels (default: 1280).")},
                     {"quality", propInt("JPEG quality 10-100 (default: 82).")},
                     {"format", propStr("'jpeg' (default) or 'png'.")},
                     {"save_path", propStr("Optional file path to also save the screenshot on disk.")}
                 }),
        makeTool("screenshot_region",
                 "Capture and zoom into a specific rectangular region {x, y, width, height} in logical screen coordinates to read small text clearly.",
                 {
                     {"x", propInt("Top-left X coordinate.")},
                     {"y", propInt("Top-left Y coordinate.")},
                     {"width", propInt("Region width in pixels.")},
                     {"height", propInt("Region height in pixels.")},
                     {"max_width", propInt("Max output width (default: 1280).")},
                     {"quality", propInt("JPEG quality 10-100 (default: 88).")},
                     {"format", propStr("'jpeg' (default) or 'png'.")}
                 }, {"x", "y", "width", "height"}),
        makeTool("get_ui_tree",
                 "Read interactive UI elements (stable IDs, roles, names, input values, coords) from the accessibility tree without taking a screenshot. Ultra-fast (~10-30ms).",
                 {
                     {"window", propStr("Optional window class/title (supports background windows).")},
                     {"diff_only", propBool("Only show newly appeared elements (default: false).")}
                 }),
        makeTool("read_ui_text",
                 "Read ground-truth visible text directly from the application via AT-SPI. Works on focused or background windows.",
                 {
                     {"window", propStr("Optional window class/title (supports background windows).")}
                 }),
        makeTool("click",
                 "Click a UI element by 'name' (preferred), 'id', or pixel coords (x, y). Automatically verifies UI change and falls back to AT-SPI doAction if pointer misses or window is in background.",
                 {
                     {"name", propStr("Accessible name of the element (preferred over id).")},
                     {"id", propInt("Stable element ID from observe/get_ui_tree.")},
                     {"x", propInt("Pixel X coordinate (fallback for canvas/non-a11y UI).")},
                     {"y", propInt("Pixel Y coordinate.")},
                     {"button", propStr("'left' (default), 'right', or 'middle'.")},
                     {"window", propStr("Optional target window class/title (supports background windows).")},
                     {"background", propBool("If true, interact via AT-SPI without focusing the window (default: false).")},
                     {"wait_ms", propInt("Max milliseconds to poll for UI settle after click (default: 350).")},
                     {"with_screenshot", propBool("Attach a fresh screenshot after the action (default: false).")}
                 }),
        makeTool("double_click",
                 "Double-click an element by 'name', 'id', or pixel coords (x, y).",
                 {
                     {"name", propStr("Element name.")},
                     {"id", propInt("Element ID.")},
                     {"x", propInt("Pixel X.")},
                     {"y", propInt("Pixel Y.")},
                     {"button", propStr("'left' (default), 'right', or 'middle'.")},
                     {"window", propStr("Optional target window.")},
                     {"wait_ms", propInt("Max UI settle poll ms (default: 350).")},
                     {"with_screenshot", propBool("Attach screenshot after action (default: false).")}
                 }),
        makeTool("right_click",
                 "Right-click an element by 'name', 'id', or pixel coords (x, y) to open context menus.",
                 {
                     {"name", propStr("Element name.")},
                     {"id", propInt("Element ID.")},
                     {"x", propInt("Pixel X.")},
                     {"y", propInt("Pixel Y.")},
                     {"window", propStr("Optional target window.")},
                     {"wait_ms", propInt("Max UI settle poll ms (default: 350).")},
                     {"with_screenshot", propBool("Attach screenshot after action (default: false).")}
                 }),
        makeTool("hover",
                 "Move the mouse pointer over an element ('name'/'id') or pixel coords (x, y) without clicking.",
                 {
                     {"name", propStr("Element name.")},
                     {"id", propInt("Element ID.")},
                     {"x", propInt("Pixel X.")},
                     {"y", propInt("Pixel Y.")},
                     {"window", propStr("Optional target window.")}
                 }),
        makeTool("drag",
                 "Drag and drop from a start point (from_x/from_y or from_name/from_id) to a destination (to_x/to_y or to_name/to_id).",
                 {
                     {"from_x", propInt("Start X.")}, {"from_y", propInt("Start Y.")},
                     {"from_name", propStr("Start element name.")}, {"from_id", propInt("Start element ID.")},
                     {"to_x", propInt("End X.")}, {"to_y", propInt("End Y.")},
                     {"to_name", propStr("End element name.")}, {"to_id", propInt("End element ID.")},
                     {"button", propStr("'left' (default), 'right', or 'middle'.")},
                     {"steps", propInt("Interpolation steps (default: 10).")},
                     {"window", propStr("Optional target window.")},
                     {"wait_ms", propInt("Max UI settle poll ms (default: 350).")},
                     {"with_screenshot", propBool("Attach screenshot after drag (default: false).")}
                 }),
        makeTool("scroll",
                 "Scroll vertically (dy) and/or horizontally (dx), optionally at a specific element or coordinate.",
                 {
                     {"dy", propInt("Vertical scroll ticks (positive=down, negative=up).")},
                     {"dx", propInt("Horizontal scroll ticks (positive=right, negative=left).")},
                     {"name", propStr("Optional element name to move cursor to first.")},
                     {"id", propInt("Optional element ID.")},
                     {"x", propInt("Optional X coordinate.")},
                     {"y", propInt("Optional Y coordinate.")},
                     {"window", propStr("Optional target window.")},
                     {"with_screenshot", propBool("Attach screenshot after scroll (default: false).")}
                 }),
        makeTool("type_text",
                 "Type text into an input element ('name'/'id') or current focus. Automatically handles Unicode/Vietnamese via clipboard paste (restoring previous clipboard). Supports background windows via AT-SPI.",
                 {
                     {"text", propStr("Text string to type.")},
                     {"name", propStr("Optional input element name to focus before typing.")},
                     {"id", propInt("Optional input element ID.")},
                     {"window", propStr("Optional target window (supports background windows).")},
                     {"background", propBool("Write directly via AT-SPI EditableText without focusing window (default: false).")},
                     {"clear", propBool("Clear existing field content first (default: false).")},
                     {"enter", propBool("Press Enter after typing (default: false).")},
                     {"use_clipboard", propBool("Force clipboard paste even for ASCII text (default: false).")},
                     {"wait_ms", propInt("Max UI settle poll ms (default: 300).")},
                     {"with_screenshot", propBool("Attach screenshot after typing (default: false).")}
                 }, {"text"}),
        makeTool("press_key",
                 "Press, hold ('down'), or release ('up') a key or key combination (e.g. 'enter', 'ctrl+c', 'alt+tab', 'shift').",
                 {
                     {"keys", propStr("Key or '+'-separated combo (e.g. 'ctrl+l', 'return', 'escape').")},
                     {"action", propStr("'press' (default), 'down', or 'up'.")},
                     {"window", propStr("Optional window to focus before sending keys.")},
                     {"wait_ms", propInt("Max UI settle poll ms (default: 250).")},
                     {"with_screenshot", propBool("Attach screenshot after key press (default: false).")}
                 }, {"keys"}),
        makeTool("clipboard",
                 "Read or write the system clipboard.",
                 {
                     {"action", propStr("'get' or 'set'.")},
                     {"text", propStr("Text to set (required when action='set').")}
                 }, {"action"}),
        makeTool("window",
                 "Manage desktop windows: list, focus, close, move_resize, maximize, minimize, restore, or launch_app (detached).",
                 {
                     {"action", propStr("One of: 'list', 'focus', 'close', 'move_resize', 'maximize', 'minimize', 'restore', 'launch_app'.")},
                     {"window", propStr("Window class or title match (for focus/close/move_resize/maximize/minimize/restore).")},
                     {"command", propStr("Shell command to launch detached (for launch_app).")},
                     {"x", propInt("New X position (for move_resize).")},
                     {"y", propInt("New Y position (for move_resize).")},
                     {"width", propInt("New width (for move_resize).")},
                     {"height", propInt("New height (for move_resize).")}
                 }, {"action"}),
        makeTool("wait",
                 "Wait for a duration or poll until a specific UI element appears.",
                 {
                     {"seconds", propInt("Seconds to wait (1-20, default: 2) when wait_for_name is not set.")},
                     {"wait_for_name", propStr("Optional element name to poll for until it appears.")},
                     {"window", propStr("Optional window to poll (supports background windows).")},
                     {"timeout_seconds", propInt("Max seconds to wait for wait_for_name (default: 10).")}
                 }),
        makeTool("batch",
                 "Execute a sequence of GUI actions in a single low-latency round-trip (e.g., [click answer, click Next]) with an optional final screenshot. Greatly reduces LLM turns and latency.",
                 {
                     {"actions", {
                         {"type", "array"},
                         {"description", "Ordered list of action objects: [{\"tool\": \"click|double_click|right_click|hover|drag|scroll|type_text|press_key|wait|window\", \"args\": {...}}]."},
                         {"items", {
                             {"type", "object"},
                             {"properties", {
                                 {"tool", propStr("Tool name to execute.")},
                                 {"args", {{"type", "object"}, {"description", "Arguments object for the tool."}}}
                             }},
                             {"required", json::array({"tool"})}
                         }}
                     }},
                     {"delay_ms", propInt("Delay in ms between consecutive actions (default: 60).")},
                     {"stop_on_error", propBool("Stop immediately if an action fails (default: true).")},
                     {"with_screenshot", propBool("Capture and attach one final screenshot after the batch completes (default: false).")},
                     {"max_width", propInt("Max screenshot width when with_screenshot=true (default: 1920).")},
                     {"quality", propInt("JPEG quality 10-100 (default: 82).")},
                     {"save_path", propStr("Optional file path to save final screenshot.")}
                 }, {"actions"}),
        makeTool("doctor",
                 "Diagnose environment health: desktop session, AT-SPI, window manager, screenshot backends, input driver, clipboard, and safety policy.",
                 json::object())
    });
}

std::optional<std::string> ComputerController::checkWindowSafety(const std::string& window_match) {
    if (!plat_.wm) return std::nullopt;
    auto win = window_match.empty() ? plat_.wm->activeWindow() : plat_.wm->findWindow(window_match);
    if (win) {
        return safety_.checkAppAllowed(win->app_class, win->title);
    }
    if (!window_match.empty()) {
        return safety_.checkAppAllowed(window_match, window_match);
    }
    return std::nullopt;
}

std::optional<UiElement> ComputerController::resolveElement(const json& args,
                                                            const std::string& window_match,
                                                            bool want_input,
                                                            std::string& err_out) {
    if (!plat_.a11y) { err_out = "Accessibility backend unavailable."; return std::nullopt; }
    // Refresh if snapshot is empty or targeting a different window
    const auto& snap = plat_.a11y->lastSnapshot();
    if (!snap.ok || (!window_match.empty() &&
        snap.window.app_class.find(window_match) == std::string::npos &&
        snap.window.title.find(window_match) == std::string::npos)) {
        plat_.a11y->refresh(window_match);
    }

    if (args.contains("name") && args["name"].is_string()) {
        const std::string want = args["name"].get<std::string>();
        std::vector<std::string> ambig;
        if (auto el = plat_.a11y->byName(want, want_input ? kInputRoles : kClickRoles, &ambig)) {
            return el;
        }
        // Fallback: if model passed numeric ID string into "name"
        bool digits = !want.empty() && std::all_of(want.begin(), want.end(), ::isdigit);
        if (digits && ambig.empty()) {
            try {
                if (auto by_id = plat_.a11y->byId(std::stoi(want))) return by_id;
            } catch (...) {}
        }
        if (!ambig.empty()) {
            std::ostringstream oss;
            oss << "Ambiguous element name \"" << want << "\". Matches:\n";
            for (const auto& a : ambig) oss << "  " << a << "\n";
            oss << "Use 'id' to disambiguate.";
            err_out = oss.str();
        } else {
            err_out = "No element named \"" + want + "\" found in window \"" +
                      plat_.a11y->lastSnapshot().window.app_class + "\".";
        }
        return std::nullopt;
    }

    if (args.contains("id") && args["id"].is_number_integer()) {
        int id = args["id"].get<int>();
        if (auto el = plat_.a11y->byId(id)) return el;
        err_out = "Element id=" + std::to_string(id) + " not found in current UI snapshot.";
        return std::nullopt;
    }

    err_out = "Provide 'name', 'id', or pixel coordinates (x, y).";
    return std::nullopt;
}

void ComputerController::waitForUiSettle(const std::string& window_match,
                                         const std::string& before_text,
                                         int max_wait_ms) {
    if (max_wait_ms <= 0) return;
    max_wait_ms = std::clamp(max_wait_ms, 20, 5000);

    // If the app does not expose AT-SPI text nodes (e.g. Chrome without renderer a11y,
    // canvas, games), polling readText() will never see a text diff — avoid wasting
    // 350ms polling and do a short settle sleep instead.
    const bool has_a11y_text = !before_text.empty() &&
                               before_text.find("(no text nodes exposed") == std::string::npos;
    if (!has_a11y_text || !plat_.a11y) {
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(max_wait_ms, 70)));
        return;
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_wait_ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(60, max_wait_ms)));

    while (std::chrono::steady_clock::now() < deadline) {
        auto now_text = plat_.a11y->readText(window_match).value_or("");
        if (now_text != before_text) {
            return; // UI already settled/changed!
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
}

std::pair<int, int> ComputerController::mapCoords(int x, int y, const json& args) const {
    if (args.value("coord_space", "screen") == "image" && last_shot_w_ > 0 && last_shot_h_ > 0) {
        if (auto mon = plat_.wm ? plat_.wm->primaryMonitor() : std::nullopt;
            mon && mon->logical_w > 0 && mon->logical_h > 0) {
            int sx = static_cast<int>(std::lround(static_cast<double>(x) * mon->logical_w / last_shot_w_));
            int sy = static_cast<int>(std::lround(static_cast<double>(y) * mon->logical_h / last_shot_h_));
            return {sx, sy};
        }
    }
    return {x, y};
}

ToolOutput ComputerController::encodeImageOutput(RawImage raw,
                                                 const std::string& header_text,
                                                 const json& args) {
    ToolOutput out;
    int max_w = args.value("max_width", 1920);
    int qual  = args.value("quality", 82);
    std::string fmt = args.value("format", "jpeg");

    RawImage scaled = img::resizeToMaxWidth(raw, max_w);
    auto enc = img::encodeToMemory(scaled, fmt, qual);
    if (!enc) {
        out.ok = false;
        out.text = "Failed to encode screenshot image.";
        return out;
    }

    last_shot_w_ = enc->width;
    last_shot_h_ = enc->height;

    if (args.contains("save_path") && args["save_path"].is_string()) {
        std::string sp = args["save_path"].get<std::string>();
        if (!sp.empty()) img::saveBytes(sp, enc->bytes);
    }

    out.ok = true;
    out.image_base64 = base64::encode(enc->bytes);
    out.image_mime   = enc->mime_type;
    std::ostringstream oss;
    oss << "[Screenshot image=" << enc->width << "x" << enc->height;
    if (auto mon = plat_.wm ? plat_.wm->primaryMonitor() : std::nullopt; mon && mon->logical_w > 0) {
        oss << " screen=" << mon->logical_w << "x" << mon->logical_h;
    }
    oss << " " << enc->mime_type
        << " (" << (enc->bytes.size() / 1024) << " KB) via " << plat_.screen->lastBackend() << "]\n";
    if (!header_text.empty()) oss << header_text;
    out.text = oss.str();
    return out;
}

void ComputerController::attachOptionalScreenshot(ToolOutput& out,
                                                  const json& args,
                                                  const std::string& window_match) {
    if (!args.value("with_screenshot", false) || !plat_.screen) return;
    std::string serr;
    auto raw = plat_.screen->captureFull(serr);
    if (!raw) return;

    int max_w = args.value("max_width", 1280);
    RawImage scaled = img::resizeToMaxWidth(*raw, max_w);
    if (auto enc = img::encodeToMemory(scaled, "jpeg", args.value("quality", 82))) {
        if (args.contains("save_path") && args["save_path"].is_string()) {
            std::string sp = args["save_path"].get<std::string>();
            if (!sp.empty()) img::saveBytes(sp, enc->bytes);
        }
        last_shot_w_ = enc->width;
        last_shot_h_ = enc->height;
        out.image_base64 = base64::encode(enc->bytes);
        out.image_mime   = enc->mime_type;
    }
}

ToolOutput ComputerController::toolObserve(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    const bool include_img = args.value("include_image", true);
    const bool use_som     = args.value("som", true);
    const bool diff_only   = args.value("diff_only", false);

    UiSnapshot snap = plat_.a11y->refresh(win);

    std::ostringstream text;
    text << plat_.a11y->renderList(diff_only) << "\n"
         << plat_.a11y->renderState()
         << plat_.a11y->renderChanges();

    if (!include_img || !plat_.screen) {
        return {true, text.str(), std::nullopt, ""};
    }

    std::string serr;
    auto raw = plat_.screen->captureFull(serr);
    if (!raw) {
        return {true, "[Warning: screenshot failed: " + serr + "]\n" + text.str(), std::nullopt, ""};
    }

    int max_w = args.value("max_width", 1280);
    RawImage scaled = img::resizeToMaxWidth(*raw, max_w);

    if (use_som && snap.ok && !snap.elements.empty()) {
        auto mon = plat_.wm ? plat_.wm->primaryMonitor() : std::nullopt;
        double sx = (mon && mon->logical_w > 0) ? (static_cast<double>(scaled.width) / mon->logical_w) : 1.0;
        double sy = (mon && mon->logical_h > 0) ? (static_cast<double>(scaled.height) / mon->logical_h) : 1.0;

        std::vector<som::Box> boxes;
        for (const auto& e : snap.elements) {
            if (e.has_coords) boxes.push_back({e.id, e.bbox.x, e.bbox.y, e.bbox.w, e.bbox.h});
        }
        if (!boxes.empty()) {
            som::annotateInPlace(scaled, boxes, sx, sy);
        }
    }

    return encodeImageOutput(std::move(scaled), text.str(), args);
}

ToolOutput ComputerController::toolScreenshot(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    std::string serr;
    auto raw = plat_.screen->captureFull(serr);
    if (!raw) return {false, "Screenshot failed: " + serr, std::nullopt, ""};

    if (!win.empty() && plat_.wm) {
        if (auto w = plat_.wm->findWindow(win); w && w->origin_known && w->rect.valid()) {
            auto mon = plat_.wm->primaryMonitor();
            double sx = (mon && mon->logical_w > 0) ? (static_cast<double>(raw->width) / mon->logical_w) : 1.0;
            double sy = (mon && mon->logical_h > 0) ? (static_cast<double>(raw->height) / mon->logical_h) : 1.0;
            Rect r{
                static_cast<int>(w->rect.x * sx), static_cast<int>(w->rect.y * sy),
                static_cast<int>(w->rect.w * sx), static_cast<int>(w->rect.h * sy)
            };
            RawImage cropped = img::crop(*raw, r);
            if (!cropped.empty()) raw = std::move(cropped);
        }
    }
    return encodeImageOutput(std::move(*raw), "", args);
}

ToolOutput ComputerController::toolScreenshotRegion(const json& args) {
    if (!args.contains("x") || !args.contains("y") || !args.contains("width") || !args.contains("height")) {
        return {false, "screenshot_region requires x, y, width, height.", std::nullopt, ""};
    }
    std::string serr;
    auto raw = plat_.screen->captureFull(serr);
    if (!raw) return {false, "Screenshot failed: " + serr, std::nullopt, ""};

    auto mon = plat_.wm ? plat_.wm->primaryMonitor() : std::nullopt;
    double sx = (mon && mon->logical_w > 0) ? (static_cast<double>(raw->width) / mon->logical_w) : 1.0;
    double sy = (mon && mon->logical_h > 0) ? (static_cast<double>(raw->height) / mon->logical_h) : 1.0;

    Rect r{
        static_cast<int>(args["x"].get<int>() * sx),
        static_cast<int>(args["y"].get<int>() * sy),
        static_cast<int>(args["width"].get<int>() * sx),
        static_cast<int>(args["height"].get<int>() * sy)
    };
    RawImage cropped = img::crop(*raw, r);
    if (cropped.empty()) return {false, "Requested region is outside screen bounds.", std::nullopt, ""};

    json enc_args = args;
    if (!enc_args.contains("quality")) enc_args["quality"] = 88;
    return encodeImageOutput(std::move(cropped), "", enc_args);
}

ToolOutput ComputerController::toolGetUiTree(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};
    plat_.a11y->refresh(win);
    return {true, plat_.a11y->renderList(args.value("diff_only", false)), std::nullopt, ""};
}

ToolOutput ComputerController::toolReadUiText(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};
    auto txt = plat_.a11y->readText(win);
    if (!txt) return {false, "Could not read UI text via AT-SPI.", std::nullopt, ""};
    return {true, *txt, std::nullopt, ""};
}

ToolOutput ComputerController::toolClick(const json& args,
                                         const std::string& default_btn,
                                         int default_clicks) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    const std::string btn = args.value("button", default_btn);
    const int clicks      = default_clicks;
    const bool background = args.value("background", false);
    const int wait_ms     = args.value("wait_ms", 350);

    const std::string before = (wait_ms > 0 && plat_.a11y) ? plat_.a11y->readText(win).value_or("") : "";

    // Case 1: Pixel coordinates (x, y)
    if (args.contains("x") && args.contains("y") && !args.contains("name") && !args.contains("id")) {
        if (!win.empty() && !background && plat_.wm) plat_.wm->focusWindow(win);
        auto [px, py] = mapCoords(args["x"].get<int>(), args["y"].get<int>(), args);
        auto res = plat_.input->click(btn, clicks, px, py);
        if (!res.ok) return {false, res.error, std::nullopt, ""};

        waitForUiSettle(win, before, wait_ms);
        std::string tail = (wait_ms > 0 && plat_.a11y)
            ? ("\n" + plat_.a11y->renderState() + plat_.a11y->renderChanges())
            : "";
        ToolOutput out{true, res.message + tail, std::nullopt, ""};
        attachOptionalScreenshot(out, args, win);
        return out;
    }

    // Case 2: Element by name or id
    std::string err;
    auto el = resolveElement(args, win, /*want_input=*/false, err);
    if (!el) return {false, err, std::nullopt, ""};

    // Background mode or left single-click without coords: direct AT-SPI doAction (never steals focus!)
    if (background && btn == "left" && clicks == 1) {
        auto res = plat_.a11y->clickElement(*el, win);
        if (!res.ok) return {false, res.error, std::nullopt, ""};
        waitForUiSettle(win, before, wait_ms);
        ToolOutput out{true, "[Background AT-SPI click] " + el->label + "\n" +
                             plat_.a11y->renderState() + plat_.a11y->renderChanges(), std::nullopt, ""};
        attachOptionalScreenshot(out, args, win);
        return out;
    }

    if (!win.empty() && plat_.wm) plat_.wm->focusWindow(win);
    plat_.a11y->grabFocus(*el, win);

    bool pointer_ok = false;
    if (el->has_coords && plat_.input && plat_.input->isAvailable()) {
        auto res = plat_.input->click(btn, clicks, el->cx, el->cy);
        if (res.ok) {
            waitForUiSettle(win, before, wait_ms);
            std::string after = plat_.a11y->readText(win).value_or("");
            pointer_ok = (btn != "left" || clicks > 1 || after != before || before.empty());
        }
    }

    if (!pointer_ok && btn == "left" && clicks == 1) {
        auto res = plat_.a11y->clickElement(*el, win);
        if (!res.ok) {
            return {false, "Click failed on '" + el->label + "' (pointer & AT-SPI): " + res.error, std::nullopt, ""};
        }
        waitForUiSettle(win, before, wait_ms);
    } else if (!pointer_ok) {
        return {false, "Pointer click failed on '" + el->label + "' (no coords or input driver unavailable).", std::nullopt, ""};
    }

    ToolOutput out{true, "[Clicked " + btn + " x" + std::to_string(clicks) + ": " + el->label + "]\n" +
                         plat_.a11y->renderState() + plat_.a11y->renderChanges(), std::nullopt, ""};
    attachOptionalScreenshot(out, args, win);
    return out;
}

ToolOutput ComputerController::toolHover(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    if (args.contains("x") && args.contains("y")) {
        auto [px, py] = mapCoords(args["x"].get<int>(), args["y"].get<int>(), args);
        auto res = plat_.input->move(px, py);
        return {res.ok, res.ok ? res.message : res.error, std::nullopt, ""};
    }
    std::string err;
    auto el = resolveElement(args, win, false, err);
    if (!el) return {false, err, std::nullopt, ""};
    if (!el->has_coords) return {false, "Element '" + el->label + "' has no absolute coordinates for hover.", std::nullopt, ""};
    auto res = plat_.input->move(el->cx, el->cy);
    return {res.ok, res.ok ? res.message : res.error, std::nullopt, ""};
}

ToolOutput ComputerController::toolDrag(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};
    if (!win.empty() && plat_.wm) plat_.wm->focusWindow(win);

    std::optional<int> fx, fy, tx, ty;
    if (args.contains("from_x") && args.contains("from_y")) {
        fx = args["from_x"].get<int>();
        fy = args["from_y"].get<int>();
    } else if (args.contains("from_name") || args.contains("from_id")) {
        json q;
        if (args.contains("from_name")) q["name"] = args["from_name"];
        if (args.contains("from_id"))   q["id"]   = args["from_id"];
        std::string err;
        auto el = resolveElement(q, win, false, err);
        if (!el || !el->has_coords) return {false, "Cannot resolve start element coords: " + err, std::nullopt, ""};
        fx = el->cx; fy = el->cy;
    }

    if (args.contains("to_x") && args.contains("to_y")) {
        tx = args["to_x"].get<int>();
        ty = args["to_y"].get<int>();
    } else if (args.contains("to_name") || args.contains("to_id")) {
        json q;
        if (args.contains("to_name")) q["name"] = args["to_name"];
        if (args.contains("to_id"))   q["id"]   = args["to_id"];
        std::string err;
        auto el = resolveElement(q, win, false, err);
        if (!el || !el->has_coords) return {false, "Cannot resolve end element coords: " + err, std::nullopt, ""};
        tx = el->cx; ty = el->cy;
    }

    if (!fx || !fy || !tx || !ty) {
        return {false, "drag requires start (from_x/from_y or from_name/from_id) and end (to_x/to_y or to_name/to_id).", std::nullopt, ""};
    }

    const std::string before = plat_.a11y ? plat_.a11y->readText(win).value_or("") : "";
    auto res = plat_.input->drag(*fx, *fy, *tx, *ty, args.value("button", "left"), args.value("steps", 10));
    if (!res.ok) return {false, res.error, std::nullopt, ""};

    waitForUiSettle(win, before, args.value("wait_ms", 350));
    ToolOutput out{true, res.message + "\n" + plat_.a11y->renderChanges(), std::nullopt, ""};
    attachOptionalScreenshot(out, args, win);
    return out;
}

ToolOutput ComputerController::toolScroll(const json& args) {
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};
    if (!win.empty() && plat_.wm) plat_.wm->focusWindow(win);

    std::optional<int> x, y;
    if (args.contains("x") && args.contains("y")) {
        x = args["x"].get<int>();
        y = args["y"].get<int>();
    } else if (args.contains("name") || args.contains("id")) {
        std::string err;
        if (auto el = resolveElement(args, win, false, err); el && el->has_coords) {
            x = el->cx; y = el->cy;
        }
    }

    auto res = plat_.input->scroll(args.value("dx", 0), args.value("dy", 0), x, y);
    if (!res.ok) return {false, res.error, std::nullopt, ""};

    ToolOutput out{true, res.message, std::nullopt, ""};
    attachOptionalScreenshot(out, args, win);
    return out;
}

ToolOutput ComputerController::toolTypeText(const json& args) {
    if (!args.contains("text") || !args["text"].is_string()) {
        return {false, "type_text requires 'text' string.", std::nullopt, ""};
    }
    const std::string text = args["text"].get<std::string>();
    const std::string win  = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    const bool background = args.value("background", false);
    const bool clear      = args.value("clear", false);
    const bool enter      = args.value("enter", false);
    const bool use_clip   = args.value("use_clipboard", false);
    const int wait_ms     = args.value("wait_ms", 300);

    const std::string before = (wait_ms > 0 && plat_.a11y) ? plat_.a11y->readText(win).value_or("") : "";

    std::optional<UiElement> target_el;
    if (args.contains("name") || args.contains("id")) {
        std::string err;
        target_el = resolveElement(args, win, /*want_input=*/true, err);
        if (!target_el) return {false, err, std::nullopt, ""};

        if (background) {
            auto res = plat_.a11y->setText(*target_el, text, clear, win);
            if (!res.ok) return {false, res.error, std::nullopt, ""};
            waitForUiSettle(win, before, wait_ms);
            ToolOutput out{true, "[Background AT-SPI type] \"" + text + "\" into " + target_el->label + "\n" +
                                 plat_.a11y->renderState(), std::nullopt, ""};
            attachOptionalScreenshot(out, args, win);
            return out;
        }

        if (!win.empty() && plat_.wm) plat_.wm->focusWindow(win);
        bool focused = plat_.a11y->grabFocus(*target_el, win);
        if (!focused && target_el->has_coords && plat_.input->isAvailable()) {
            focused = plat_.input->click("left", 1, target_el->cx, target_el->cy).ok;
        }
        if (!focused) {
            auto res = plat_.a11y->setText(*target_el, text, clear, win);
            if (!res.ok) return {false, "Could not focus input or setText via AT-SPI: " + res.error, std::nullopt, ""};
            waitForUiSettle(win, before, wait_ms);
            ToolOutput out{true, "[AT-SPI setText] \"" + text + "\" into " + target_el->label + "\n" +
                                 plat_.a11y->renderState(), std::nullopt, ""};
            attachOptionalScreenshot(out, args, win);
            return out;
        }
    } else if (!win.empty() && !background && plat_.wm) {
        plat_.wm->focusWindow(win);
    }

    if (clear) {
        plat_.input->pressKey("ctrl+a", "press");
        plat_.input->pressKey("delete", "press");
    }

    auto res = plat_.input->typeText(text, use_clip);
    if (!res.ok && target_el) {
        auto at = plat_.a11y->setText(*target_el, text, clear, win);
        if (!at.ok) return {false, "Keyboard typing failed (" + res.error + ") and AT-SPI failed (" + at.error + ").", std::nullopt, ""};
        res = at;
    } else if (!res.ok) {
        return {false, res.error, std::nullopt, ""};
    }

    if (enter) {
        plat_.input->pressKey("enter", "press");
    } else if (target_el && target_el->role == "combo box") {
        plat_.input->pressKey("tab", "press");
    }

    waitForUiSettle(win, before, wait_ms);
    std::string tail = (wait_ms > 0 && plat_.a11y)
        ? ("\n" + plat_.a11y->renderState() + plat_.a11y->renderChanges())
        : "";
    ToolOutput out{true, res.message + tail, std::nullopt, ""};
    attachOptionalScreenshot(out, args, win);
    return out;
}

ToolOutput ComputerController::toolPressKey(const json& args) {
    if (!args.contains("keys") || !args["keys"].is_string()) {
        return {false, "press_key requires 'keys' string.", std::nullopt, ""};
    }
    const std::string win = args.value("window", "");
    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};
    if (!win.empty() && plat_.wm) plat_.wm->focusWindow(win);

    const int wait_ms = args.value("wait_ms", 250);
    const std::string before = (wait_ms > 0 && plat_.a11y) ? plat_.a11y->readText(win).value_or("") : "";
    auto res = plat_.input->pressKey(args["keys"].get<std::string>(), args.value("action", "press"));
    if (!res.ok) return {false, res.error, std::nullopt, ""};

    waitForUiSettle(win, before, wait_ms);
    std::string tail = (wait_ms > 0 && plat_.a11y) ? ("\n" + plat_.a11y->renderChanges()) : "";
    ToolOutput out{true, res.message + tail, std::nullopt, ""};
    attachOptionalScreenshot(out, args, win);
    return out;
}

ToolOutput ComputerController::toolClipboard(const json& args) {
    const std::string act = args.value("action", "");
    if (act == "get") {
        std::string err;
        auto val = plat_.input->getClipboard(err);
        if (!val) return {false, err, std::nullopt, ""};
        return {true, *val, std::nullopt, ""};
    }
    if (act == "set") {
        if (!args.contains("text") || !args["text"].is_string()) {
            return {false, "clipboard set requires 'text'.", std::nullopt, ""};
        }
        auto res = plat_.input->setClipboard(args["text"].get<std::string>());
        return {res.ok, res.ok ? res.message : res.error, std::nullopt, ""};
    }
    return {false, "clipboard action must be 'get' or 'set'.", std::nullopt, ""};
}

ToolOutput ComputerController::toolWindow(const json& args) {
    const std::string act = args.value("action", "");
    const std::string win = args.value("window", "");

    if (act == "list") {
        auto wins = plat_.wm->listWindows();
        std::ostringstream oss;
        oss << "Open windows (backend=" << plat_.wm->backendName() << "):\n";
        for (const auto& w : wins) {
            oss << "  - class=\"" << w.app_class << "\" title=\"" << w.title << "\" pid=" << w.pid
                << (w.focused ? " [FOCUSED]" : "")
                << (w.origin_known ? (" rect=(" + std::to_string(w.rect.x) + "," + std::to_string(w.rect.y) +
                                      "," + std::to_string(w.rect.w) + "x" + std::to_string(w.rect.h) + ")") : "")
                << "\n";
        }
        return {true, oss.str(), std::nullopt, ""};
    }

    if (act == "launch_app") {
        std::string cmd = args.value("command", "");
        if (auto denied = safety_.checkAppAllowed(cmd, cmd)) return {false, *denied, std::nullopt, ""};
        auto res = plat_.wm->launchApp(cmd);
        return {res.ok, res.ok ? res.message : res.error, std::nullopt, ""};
    }

    if (auto denied = checkWindowSafety(win)) return {false, *denied, std::nullopt, ""};

    ActionResult res;
    if (act == "focus")       res = plat_.wm->focusWindow(win);
    else if (act == "close")  res = plat_.wm->closeWindow(win);
    else if (act == "maximize" || act == "minimize" || act == "restore") {
        res = plat_.wm->setWindowState(win, act);
    } else if (act == "move_resize") {
        std::optional<int> x, y, w, h;
        if (args.contains("x") && args["x"].is_number_integer()) x = args["x"].get<int>();
        if (args.contains("y") && args["y"].is_number_integer()) y = args["y"].get<int>();
        if (args.contains("width") && args["width"].is_number_integer())  w = args["width"].get<int>();
        if (args.contains("height") && args["height"].is_number_integer()) h = args["height"].get<int>();
        res = plat_.wm->moveResizeWindow(win, x, y, w, h);
    } else {
        return {false, "Unknown window action: " + act, std::nullopt, ""};
    }
    return {res.ok, res.ok ? res.message : res.error, std::nullopt, ""};
}

ToolOutput ComputerController::toolWait(const json& args) {
    const std::string win = args.value("window", "");
    if (args.contains("wait_for_name") && args["wait_for_name"].is_string()) {
        const std::string want = args["wait_for_name"].get<std::string>();
        int timeout_s = std::clamp(args.value("timeout_seconds", 10), 1, 30);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);
        while (std::chrono::steady_clock::now() < deadline) {
            plat_.a11y->refresh(win);
            if (auto el = plat_.a11y->byName(want, {})) {
                return {true, "Element appeared: id=" + std::to_string(el->id) + " \"" + el->label + "\"", std::nullopt, ""};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        return {false, "Timed out waiting for element \"" + want + "\" after " + std::to_string(timeout_s) + "s.", std::nullopt, ""};
    }

    int secs = std::clamp(args.value("seconds", 2), 1, 20);
    std::this_thread::sleep_for(std::chrono::seconds(secs));
    plat_.a11y->refresh(win);
    return {true, "[Waited " + std::to_string(secs) + "s]\n" + plat_.a11y->renderState() + plat_.a11y->renderChanges(), std::nullopt, ""};
}

ToolOutput ComputerController::toolDoctor() {
    std::ostringstream oss;
    oss << "=== pc-control doctor ===\n"
        << "Window Manager : " << plat_.wm->backendName() << "\n"
        << "AT-SPI Engine  : " << plat_.a11y->diagnose() << "\n"
        << "Screen Capture : " << plat_.screen->diagnose() << "\n"
        << "Input Driver   : " << plat_.input->backendName()
        << (plat_.input->diagnosis().empty() ? "" : (" (" + plat_.input->diagnosis() + ")")) << "\n"
        << "Monitors       : " << plat_.wm->monitors().size() << "\n"
        << "Safety Policy  : allow=" << safety_.allowList().size()
        << " deny=" << safety_.denyList().size() << "\n"
        << "Audit Log      : " << (audit_.enabled() ? audit_.path() : "disabled") << "\n";
    return {true, oss.str(), std::nullopt, ""};
}

ToolOutput ComputerController::toolBatch(const json& args) {
    if (!args.contains("actions") || !args["actions"].is_array() || args["actions"].empty()) {
        return {false, "batch requires a non-empty 'actions' array.", std::nullopt, ""};
    }

    const int delay_ms       = std::clamp(args.value("delay_ms", 60), 0, 2000);
    const bool stop_on_error = args.value("stop_on_error", true);
    const auto& actions      = args["actions"];

    std::ostringstream oss;
    bool all_ok = true;
    int executed = 0;

    for (size_t i = 0; i < actions.size(); ++i) {
        const auto& step = actions[i];
        if (!step.is_object() || !step.contains("tool") || !step["tool"].is_string()) {
            oss << "[" << i << "] Error: action entry missing 'tool' string.\n";
            all_ok = false;
            if (stop_on_error) break;
            continue;
        }
        const std::string sub_name = step["tool"].get<std::string>();
        if (sub_name == "batch") {
            oss << "[" << i << "] Error: nested batch is not allowed.\n";
            all_ok = false;
            if (stop_on_error) break;
            continue;
        }
        json sub_args = (step.contains("args") && step["args"].is_object())
                            ? step["args"]
                            : json::object();
        // Fast defaults inside batch unless caller explicitly overrides
        if (!sub_args.contains("wait_ms")) sub_args["wait_ms"] = 0;
        sub_args["with_screenshot"] = false;

        ToolOutput sub = dispatchTool(sub_name, sub_args);
        ++executed;
        std::string first_line = sub.text;
        auto nl = first_line.find('\n');
        if (nl != std::string::npos) first_line = first_line.substr(0, nl);
        oss << "[" << i << "] " << sub_name << ": " << (sub.ok ? "OK" : "FAIL")
            << " — " << first_line << "\n";

        if (!sub.ok) {
            all_ok = false;
            if (stop_on_error) break;
        }
        if (i + 1 < actions.size() && delay_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
    }

    ToolOutput out;
    out.ok = all_ok;
    out.text = "Batch completed (" + std::to_string(executed) + "/" +
               std::to_string(actions.size()) + " actions):\n" + oss.str();

    if (args.value("with_screenshot", false)) {
        if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(std::min(delay_ms * 2, 250)));
        attachOptionalScreenshot(out, args, "");
    }
    return out;
}

ToolOutput ComputerController::dispatchTool(const std::string& name, const json& args) {
    if (name == "observe")                return toolObserve(args);
    if (name == "screenshot")             return toolScreenshot(args);
    if (name == "screenshot_region")      return toolScreenshotRegion(args);
    if (name == "get_ui_tree")            return toolGetUiTree(args);
    if (name == "read_ui_text")           return toolReadUiText(args);
    if (name == "click")                  return toolClick(args, "left", 1);
    if (name == "double_click")           return toolClick(args, "left", 2);
    if (name == "right_click")            return toolClick(args, "right", 1);
    if (name == "hover")                  return toolHover(args);
    if (name == "drag")                   return toolDrag(args);
    if (name == "scroll")                 return toolScroll(args);
    if (name == "type_text")              return toolTypeText(args);
    if (name == "press_key")              return toolPressKey(args);
    if (name == "clipboard")              return toolClipboard(args);
    if (name == "window")                 return toolWindow(args);
    if (name == "wait")                   return toolWait(args);
    if (name == "batch")                  return toolBatch(args);
    if (name == "doctor")                 return toolDoctor();
    return {false, "Unknown tool: " + name, std::nullopt, ""};
}

void ComputerController::pumpEvents() {
    if (plat_.a11y) {
        plat_.a11y->pumpEvents();
    }
}

ToolOutput ComputerController::callTool(const std::string& name, const json& args) {
    auto t0 = std::chrono::steady_clock::now();
    ToolOutput out = dispatchTool(name, args);
    pumpEvents();

    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    std::string target_win = args.value("window", "");
    if (target_win.empty() && plat_.a11y && plat_.a11y->lastSnapshot().ok) {
        target_win = plat_.a11y->lastSnapshot().window.app_class;
    }
    audit_.log(name, args, target_win, out.ok, ms, out.text);
    return out;
}

} // namespace pc
