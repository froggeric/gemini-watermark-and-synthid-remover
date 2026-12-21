#pragma once

#include <filesystem>
#include <string>

namespace wmr {

// Classification of where a macOS .app bundle is running from.
enum class AppLocation {
    Applications,  // /Applications or ~/Applications (safe permanent home)
    Translocated,  // Gatekeeper App Translocation (/private/var/folders/.../AppTranslocation/...)
    DiskImage,     // Mounted DMG (/Volumes/...)
    Other,         // Downloads, Desktop, custom folder, etc.
};

// State of the CLI symlink (default /usr/local/bin/wmr) relative to this binary.
enum class CliLinkState {
    NotInstalled,  // Nothing exists at link_path
    Current,       // Symlink exists and resolves to this exact binary
    Outdated,      // Symlink points to another existing wmr.app executable
    Broken,        // Dangling symlink pointing to a vanished wmr.app executable
    Conflict,      // Regular file, directory, or symlink to an unrelated tool
};

struct CliLinkStatus {
    bool in_app_bundle = false;
    AppLocation location = AppLocation::Other;
    std::filesystem::path bundle_path;     // e.g. /Applications/wmr.app (empty if not a bundle)
    std::filesystem::path exe_path;        // canonical executable path
    std::filesystem::path link_path;       // e.g. /usr/local/bin/wmr
    CliLinkState state = CliLinkState::NotInstalled;
    std::filesystem::path current_target;  // raw symlink target if link_path is a symlink
};

struct CliLinkResult {
    bool ok = false;
    bool cancelled = false;  // user cancelled macOS admin password prompt
    std::string code;        // stable snake_case code for API responses (empty when ok)
    std::string message;     // human-readable status / error message
};

constexpr const char* kDefaultMacosCliLinkPath = "/usr/local/bin/wmr";

// Pure classification helpers (cross-platform & unit-testable).
bool is_app_bundle_exe(const std::filesystem::path& canonical_exe);
std::filesystem::path app_bundle_path(const std::filesystem::path& canonical_exe);
AppLocation classify_app_location(const std::filesystem::path& bundle_path,
                                  const std::filesystem::path& home_dir);
bool is_wmr_bundle_target(const std::filesystem::path& target);

const char* app_location_str(AppLocation loc);
const char* cli_link_state_str(CliLinkState state);

// Inspect link_path relative to canonical_exe. Pure filesystem query; never mutates.
CliLinkStatus inspect_cli_link(const std::filesystem::path& canonical_exe,
                               const std::filesystem::path& link_path = kDefaultMacosCliLinkPath,
                               const std::filesystem::path& home_dir = {});

// Canonical path to the running executable (resolving symlinks).
std::filesystem::path canonical_executable_path();

// Default user home directory ($HOME on POSIX).
std::filesystem::path current_home_dir();

// Convenience wrapper inspecting the currently running process.
CliLinkStatus current_cli_link_status(
    const std::filesystem::path& link_path = kDefaultMacosCliLinkPath);

#ifdef __APPLE__
// Configure VK_ICD_FILENAMES / VK_LAYER_PATH for a bundled MoltenVK ICD if
// VK_ICD_FILENAMES is not already set in the environment. Replaces the legacy
// bash launcher wrapper so wmr is a single signed Mach-O binary.
void configure_macos_vulkan_env();
#endif

// Install or update the CLI symlink pointing to the running wmr executable.
//   force:          allow overwriting a conflicting file/symlink or linking from
//                   a temporary location (CLI only).
//   allow_gui_auth: when true (Web GUI button), never install from outside
//                   /Applications or ~/Applications, and use macOS admin prompt
//                   if link_path's parent directory is not writable.
//                   When false (CLI), print a sudo hint on permission error.
CliLinkResult install_cli_link(bool force = false,
                               bool allow_gui_auth = false,
                               const std::filesystem::path& link_path = kDefaultMacosCliLinkPath);

// Remove the CLI symlink if it points to wmr (or any file when force=true in CLI).
CliLinkResult uninstall_cli_link(bool force = false,
                                 bool allow_gui_auth = false,
                                 const std::filesystem::path& link_path = kDefaultMacosCliLinkPath);

}  // namespace wmr
