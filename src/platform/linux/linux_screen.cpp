#include "platform/linux/linux_screen.h"
#include "platform/linux/linux_exec.h"
#include "core/image_codec.h"

#include <chrono>
#include <dbus/dbus.h>
#include <filesystem>
#include <gio/gio.h>
#include <random>
#include <sstream>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace pc::linux_os {
namespace {

// RAII guard that temporarily disables GNOME's `event-sounds` during a portal
// screenshot so GNOME Shell does not play the camera shutter sound effect.
class GnomeSilentCaptureGuard {
public:
    GnomeSilentCaptureGuard() {
        if (envOr("PC_CONTROL_SILENT_SCREENSHOT", "1") == "0") return;
        std::string desk = toLower(envOr("XDG_CURRENT_DESKTOP"));
        if (desk.find("gnome") == std::string::npos) return;

        GSettingsSchemaSource* src = g_settings_schema_source_get_default();
        if (!src) return;
        GSettingsSchema* schema = g_settings_schema_source_lookup(src, "org.gnome.desktop.sound", TRUE);
        if (!schema) return;
        g_settings_schema_unref(schema);

        settings_ = g_settings_new("org.gnome.desktop.sound");
        if (!settings_) return;
        prev_enabled_ = (g_settings_get_boolean(settings_, "event-sounds") != FALSE);
        if (prev_enabled_) {
            g_settings_set_boolean(settings_, "event-sounds", FALSE);
            g_settings_sync();
            muted_ = true;
            // Give GNOME Shell ~25ms to pick up the dconf change before capture
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }

    ~GnomeSilentCaptureGuard() {
        if (settings_) {
            if (muted_ && prev_enabled_) {
                // Wait briefly so GNOME Shell finishes skipping the shutter sound
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                g_settings_set_boolean(settings_, "event-sounds", TRUE);
                g_settings_sync();
            }
            g_object_unref(settings_);
        }
    }

    GnomeSilentCaptureGuard(const GnomeSilentCaptureGuard&) = delete;
    GnomeSilentCaptureGuard& operator=(const GnomeSilentCaptureGuard&) = delete;

private:
    GSettings* settings_ = nullptr;
    bool prev_enabled_ = false;
    bool muted_ = false;
};

std::string randomToken() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dist(0, 15);
    std::ostringstream oss;
    oss << "pc_ctl_";
    for (int i = 0; i < 8; ++i) oss << std::hex << dist(gen);
    return oss.str();
}

std::string makeTempPngPath() {
    return "/tmp/" + randomToken() + ".png";
}

class DBusPrivateConnGuard {
public:
    explicit DBusPrivateConnGuard(DBusConnection* conn) : conn_(conn) {}
    ~DBusPrivateConnGuard() {
        if (conn_) {
            dbus_connection_close(conn_);
            dbus_connection_unref(conn_);
        }
    }
    DBusPrivateConnGuard(const DBusPrivateConnGuard&) = delete;
    DBusPrivateConnGuard& operator=(const DBusPrivateConnGuard&) = delete;
private:
    DBusConnection* conn_;
};

class DBusMatchGuard {
public:
    DBusMatchGuard(DBusConnection* conn, std::string rule)
        : conn_(conn), rule_(std::move(rule)) {}
    ~DBusMatchGuard() {
        if (conn_) {
            DBusError err;
            dbus_error_init(&err);
            dbus_bus_remove_match(conn_, rule_.c_str(), &err);
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
        }
    }
    DBusMatchGuard(const DBusMatchGuard&) = delete;
    DBusMatchGuard& operator=(const DBusMatchGuard&) = delete;
private:
    DBusConnection* conn_;
    std::string rule_;
};

} // namespace

bool LinuxScreenCapture::captureViaGnomeDbus(const std::string& dest, std::string& err_out) {
    if (!haveProgram("gdbus")) return false;
    std::string cmd =
        "gdbus call --session --dest org.gnome.Shell.Screenshot "
        "--object-path /org/gnome/Shell/Screenshot "
        "--method org.gnome.Shell.Screenshot.Screenshot false false " +
        shellQuote(dest);
    auto out = runCapture(cmd, 5000);
    if (out && out->find("true") != std::string::npos) {
        std::error_code ec;
        if (fs::exists(dest, ec) && fs::file_size(dest, ec) > 0) {
            last_backend_ = "gnome-shell-dbus";
            return true;
        }
    }
    err_out = "gnome-shell-dbus unavailable or denied";
    return false;
}

bool LinuxScreenCapture::captureViaPortal(std::string& file_path_out, std::string& err_out) {
    GnomeSilentCaptureGuard silent_guard;

    DBusError err;
    dbus_error_init(&err);

    // Use a private session bus connection that is explicitly closed on return,
    // so long-lived `pc-control mcp` never leaves an idle unpumped D-Bus socket.
    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err) || !conn) {
        err_out = dbus_error_is_set(&err) ? err.message : "Failed to connect session D-Bus";
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        return false;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    DBusPrivateConnGuard conn_guard(conn);

    const char* unique_name = dbus_bus_get_unique_name(conn);
    std::string sender = unique_name ? unique_name + 1 : "";
    for (auto& c : sender) if (c == '.') c = '_';

    std::string handle_token = randomToken();
    std::string expected_handle =
        "/org/freedesktop/portal/desktop/request/" + sender + "/" + handle_token;

    std::string match_rule =
        "type='signal',interface='org.freedesktop.portal.Request',"
        "member='Response',path='" + expected_handle + "'";
    dbus_bus_add_match(conn, match_rule.c_str(), &err);
    if (dbus_error_is_set(&err)) {
        err_out = err.message;
        dbus_error_free(&err);
        return false;
    }
    dbus_connection_flush(conn);
    DBusMatchGuard guard(conn, match_rule);

    DBusMessage* msg = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Screenshot",
        "Screenshot");

    const char* parent_window = "";
    DBusMessageIter iter, options_iter, entry_iter, variant_iter;
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &parent_window);

    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &options_iter);

    // handle_token
    {
        const char* key = "handle_token";
        const char* val = handle_token.c_str();
        dbus_message_iter_open_container(&options_iter, DBUS_TYPE_DICT_ENTRY, nullptr, &entry_iter);
        dbus_message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        dbus_message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "s", &variant_iter);
        dbus_message_iter_append_basic(&variant_iter, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(&entry_iter, &variant_iter);
        dbus_message_iter_close_container(&options_iter, &entry_iter);
    }
    // interactive = false (silent capture once permitted)
    {
        const char* key = "interactive";
        dbus_bool_t val = FALSE;
        dbus_message_iter_open_container(&options_iter, DBUS_TYPE_DICT_ENTRY, nullptr, &entry_iter);
        dbus_message_iter_append_basic(&entry_iter, DBUS_TYPE_STRING, &key);
        dbus_message_iter_open_container(&entry_iter, DBUS_TYPE_VARIANT, "b", &variant_iter);
        dbus_message_iter_append_basic(&variant_iter, DBUS_TYPE_BOOLEAN, &val);
        dbus_message_iter_close_container(&entry_iter, &variant_iter);
        dbus_message_iter_close_container(&options_iter, &entry_iter);
    }

    dbus_message_iter_close_container(&iter, &options_iter);

    DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
    dbus_message_unref(msg);
    if (dbus_error_is_set(&err) || !reply) {
        err_out = dbus_error_is_set(&err) ? err.message : "No reply from xdg-desktop-portal";
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        return false;
    }
    dbus_message_unref(reply);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    bool got = false;
    uint32_t code = 1;
    std::string uri;

    while (std::chrono::steady_clock::now() < deadline) {
        dbus_connection_read_write(conn, 100);
        DBusMessage* sig = dbus_connection_pop_message(conn);
        if (!sig) continue;

        bool is_ours =
            dbus_message_is_signal(sig, "org.freedesktop.portal.Request", "Response") &&
            dbus_message_get_path(sig) != nullptr &&
            expected_handle == dbus_message_get_path(sig);
        if (!is_ours) {
            dbus_message_unref(sig);
            continue;
        }

        DBusMessageIter sig_iter;
        dbus_message_iter_init(sig, &sig_iter);
        dbus_message_iter_get_basic(&sig_iter, &code);
        if (code == 0) {
            dbus_message_iter_next(&sig_iter);
            DBusMessageIter dict_iter;
            dbus_message_iter_recurse(&sig_iter, &dict_iter);
            while (dbus_message_iter_get_arg_type(&dict_iter) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter entry, variant;
                dbus_message_iter_recurse(&dict_iter, &entry);
                const char* k = nullptr;
                dbus_message_iter_get_basic(&entry, &k);
                dbus_message_iter_next(&entry);
                dbus_message_iter_recurse(&entry, &variant);
                if (k && std::string(k) == "uri") {
                    const char* u = nullptr;
                    dbus_message_iter_get_basic(&variant, &u);
                    if (u) uri = u;
                }
                dbus_message_iter_next(&dict_iter);
            }
        }
        got = true;
        dbus_message_unref(sig);
        break;
    }

    if (!got) { err_out = "Portal screenshot timed out"; return false; }
    if (code != 0) { err_out = "Portal screenshot cancelled/denied (code=" + std::to_string(code) + ")"; return false; }
    if (uri.empty()) { err_out = "Portal returned empty URI"; return false; }

    const std::string prefix = "file://";
    file_path_out = (uri.rfind(prefix, 0) == 0) ? uri.substr(prefix.size()) : uri;
    last_backend_ = "xdg-desktop-portal";
    return fs::exists(file_path_out);
}

bool LinuxScreenCapture::captureViaCliFallback(const std::string& dest, std::string& err_out) {
    const std::string q = shellQuote(dest);
    struct Cand { const char* name; std::string cmd; bool ok; };
    const std::vector<Cand> cands = {
        {"grim",               "grim " + q,                            haveProgram("grim")},
        {"gnome-screenshot",   "gnome-screenshot -f " + q,             haveProgram("gnome-screenshot")},
        {"spectacle",          "spectacle -b -n -o " + q,              haveProgram("spectacle")},
        {"imagemagick-import", "import -window root " + q,             haveProgram("import")},
        {"scrot",              "scrot -o " + q,                        haveProgram("scrot")},
    };
    for (const auto& c : cands) {
        if (!c.ok) continue;
        std::error_code ec;
        fs::remove(dest, ec);
        if (runQuiet(c.cmd, 5000) && fs::exists(dest, ec) && fs::file_size(dest, ec) > 0) {
            last_backend_ = c.name;
            return true;
        }
    }
    err_out = "No screenshot CLI succeeded (tried grim, gnome-screenshot, spectacle, import, scrot).";
    return false;
}

std::optional<RawImage> LinuxScreenCapture::captureFull(std::string& error_out) {
    const std::string tmp_path = makeTempPngPath();
    std::string err1, err2, err3;

    // 1. Try silent GNOME Shell D-Bus first (fastest on GNOME, zero permission popup)
    if (captureViaGnomeDbus(tmp_path, err1)) {
        auto img = img::loadFromFile(tmp_path);
        std::error_code ec;
        fs::remove(tmp_path, ec);
        if (img) return img;
    }

    // 2. Try fast CLI tools on wlroots/X11 (grim is ~30ms on Hyprland/Sway)
    if (haveProgram("grim") &&
        (!envOr("HYPRLAND_INSTANCE_SIGNATURE").empty() || !envOr("SWAYSOCK").empty())) {
        if (captureViaCliFallback(tmp_path, err3)) {
            auto img = img::loadFromFile(tmp_path);
            std::error_code ec;
            fs::remove(tmp_path, ec);
            if (img) return img;
        }
    }

    // 3. Try xdg-desktop-portal (works universally on GNOME Wayland & KDE Wayland)
    std::string portal_path;
    if (captureViaPortal(portal_path, err2)) {
        auto img = img::loadFromFile(portal_path);
        // Remove portal's temp screenshot so we don't pollute ~/Pictures
        std::error_code ec;
        fs::remove(portal_path, ec);
        if (img) return img;
    }

    // 4. Final CLI fallback
    if (captureViaCliFallback(tmp_path, err3)) {
        auto img = img::loadFromFile(tmp_path);
        std::error_code ec;
        fs::remove(tmp_path, ec);
        if (img) return img;
    }

    error_out = "Screenshot failed. gnome-dbus: " + err1 +
                " | portal: " + err2 + " | cli: " + err3;
    return std::nullopt;
}

std::string LinuxScreenCapture::diagnose() {
    std::ostringstream oss;
    oss << "session=" << envOr("XDG_SESSION_TYPE", "unknown")
        << ", desktop=" << envOr("XDG_CURRENT_DESKTOP", "unknown")
        << ", gdbus=" << (haveProgram("gdbus") ? "yes" : "no")
        << ", grim=" << (haveProgram("grim") ? "yes" : "no")
        << ", gnome-screenshot=" << (haveProgram("gnome-screenshot") ? "yes" : "no")
        << ", scrot=" << (haveProgram("scrot") ? "yes" : "no");
    return oss.str();
}

} // namespace pc::linux_os
