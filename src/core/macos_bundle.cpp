#include "core/macos_bundle.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <vector>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <sys/wait.h>
#include <unistd.h>
#elif !defined(_WIN32)
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace wmr {
namespace {

bool is_subpath_of(const fs::path& path, const fs::path& base) {
    if (base.empty() || path.empty()) return false;
    auto p_it = path.begin();
    auto b_it = base.begin();
    for (; b_it != base.end(); ++b_it, ++p_it) {
        if (b_it->empty()) continue;
        if (p_it == path.end() || *p_it != *b_it) return false;
    }
    return true;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

#ifdef __APPLE__
std::string sh_single_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out += "'";
    return out;
}

std::string applescript_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\' || c == '"') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

bool path_safe_for_admin_shell(const std::string& s) {
    for (char c : s) {
        if (c == '\0' || c == '\n' || c == '\r') return false;
    }
    return !s.empty();
}

// Run a shell command with macOS administrator privileges via osascript.
// Uses fork + execv (no outer /bin/sh) and captures stderr to distinguish
// user cancellation (-128 / "User canceled") from real errors.
struct AdminExecResult {
    bool ok = false;
    bool cancelled = false;
    std::string err;
};

AdminExecResult run_macos_admin_shell(const std::string& shell_cmd) {
    AdminExecResult r;
    const std::string script =
        "do shell script \"" + applescript_escape(shell_cmd) +
        "\" with administrator privileges";

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        r.err = "Could not create pipe for administrator prompt.";
        return r;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        r.err = "Could not start administrator prompt.";
        return r;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDERR_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        char* const argv[] = {
            const_cast<char*>("/usr/bin/osascript"),
            const_cast<char*>("-e"),
            const_cast<char*>(script.c_str()),
            nullptr,
        };
        execv("/usr/bin/osascript", argv);
        _exit(127);
    }

    close(pipefd[1]);
    std::string out;
    char buf[512];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        out.append(buf, static_cast<std::size_t>(n));
    }
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        r.ok = true;
        return r;
    }

    // AppleScript reports -128 / "User canceled" when the user presses Cancel.
    if (out.find("-128") != std::string::npos ||
        out.find("User canceled") != std::string::npos ||
        out.find("User cancelled") != std::string::npos) {
        r.cancelled = true;
        r.err = "Cancelled.";
        return r;
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    r.err = out.empty() ? "Administrator command failed." : out;
    return r;
}

bool is_permission_error(const std::error_code& ec) {
    return ec == std::errc::permission_denied ||
           ec == std::errc::operation_not_permitted ||
           ec == std::errc::read_only_file_system;
}
#endif

}  // namespace

bool is_app_bundle_exe(const fs::path& canonical_exe) {
    if (canonical_exe.empty()) return false;
    const fs::path macos_dir = canonical_exe.parent_path();
    if (macos_dir.filename() != "MacOS") return false;
    const fs::path contents_dir = macos_dir.parent_path();
    if (contents_dir.filename() != "Contents") return false;
    const fs::path app_dir = contents_dir.parent_path();
    return to_lower_ascii(app_dir.extension().string()) == ".app";
}

fs::path app_bundle_path(const fs::path& canonical_exe) {
    if (!is_app_bundle_exe(canonical_exe)) return {};
    return canonical_exe.parent_path().parent_path().parent_path();
}

AppLocation classify_app_location(const fs::path& bundle_path, const fs::path& home_dir) {
    if (bundle_path.empty()) return AppLocation::Other;
    const std::string s = bundle_path.generic_string();
    if (s.find("/AppTranslocation/") != std::string::npos) {
        return AppLocation::Translocated;
    }
    if (is_subpath_of(bundle_path, fs::path("/Volumes"))) {
        return AppLocation::DiskImage;
    }
    if (is_subpath_of(bundle_path, fs::path("/Applications"))) {
        return AppLocation::Applications;
    }
    if (!home_dir.empty() && is_subpath_of(bundle_path, home_dir / "Applications")) {
        return AppLocation::Applications;
    }
    return AppLocation::Other;
}

bool is_wmr_bundle_target(const fs::path& target) {
    if (target.empty()) return false;
    if (is_app_bundle_exe(target)) {
        const std::string app_name = to_lower_ascii(app_bundle_path(target).filename().string());
        const std::string exe_name = to_lower_ascii(target.filename().string());
        return exe_name == "wmr" || app_name == "wmr.app";
    }
    return false;
}

const char* app_location_str(AppLocation loc) {
    switch (loc) {
        case AppLocation::Applications: return "applications";
        case AppLocation::Translocated: return "translocated";
        case AppLocation::DiskImage:    return "disk_image";
        case AppLocation::Other:        return "other";
    }
    return "other";
}

const char* cli_link_state_str(CliLinkState state) {
    switch (state) {
        case CliLinkState::NotInstalled: return "not_installed";
        case CliLinkState::Current:      return "current";
        case CliLinkState::Outdated:     return "outdated";
        case CliLinkState::Broken:       return "broken";
        case CliLinkState::Conflict:     return "conflict";
    }
    return "not_installed";
}

CliLinkStatus inspect_cli_link(const fs::path& canonical_exe,
                               const fs::path& link_path,
                               const fs::path& home_dir) {
    CliLinkStatus st;
    st.exe_path = canonical_exe;
    st.link_path = link_path;
    st.in_app_bundle = is_app_bundle_exe(canonical_exe);
    if (st.in_app_bundle) {
        st.bundle_path = app_bundle_path(canonical_exe);
        st.location = classify_app_location(st.bundle_path, home_dir);
    }

    std::error_code ec;
    const fs::file_status lstat = fs::symlink_status(link_path, ec);
    if (ec || lstat.type() == fs::file_type::not_found) {
        st.state = CliLinkState::NotInstalled;
        return st;
    }

    if (lstat.type() != fs::file_type::symlink) {
        st.state = CliLinkState::Conflict;
        return st;
    }

    const fs::path raw_target = fs::read_symlink(link_path, ec);
    if (ec) {
        st.state = CliLinkState::Conflict;
        return st;
    }
    st.current_target = raw_target;

    fs::path resolved_target = raw_target.is_absolute()
        ? raw_target
        : (link_path.parent_path() / raw_target);
    std::error_code canon_ec;
    const fs::path target_norm = fs::weakly_canonical(resolved_target, canon_ec);
    const fs::path exe_norm = fs::weakly_canonical(canonical_exe, canon_ec);

    std::error_code ex_ec;
    const bool target_exists = fs::exists(resolved_target, ex_ec);

    if (target_exists && target_norm == exe_norm) {
        st.state = CliLinkState::Current;
    } else if (is_wmr_bundle_target(target_norm) || is_wmr_bundle_target(raw_target)) {
        st.state = target_exists ? CliLinkState::Outdated : CliLinkState::Broken;
    } else {
        st.state = CliLinkState::Conflict;
    }
    return st;
}

fs::path canonical_executable_path() {
    std::error_code ec;
#ifdef __APPLE__
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    if (sz > 0) {
        std::vector<char> buf(sz);
        if (_NSGetExecutablePath(buf.data(), &sz) == 0) {
            return fs::weakly_canonical(fs::path(buf.data()), ec);
        }
    }
#elif defined(_WIN32)
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return fs::weakly_canonical(fs::path(buf), ec);
    }
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return fs::weakly_canonical(fs::path(buf), ec);
    }
#endif
    return {};
}

fs::path current_home_dir() {
    if (const char* h = std::getenv("HOME"); h && h[0]) {
        return fs::path(h);
    }
    return {};
}

CliLinkStatus current_cli_link_status(const fs::path& link_path) {
    return inspect_cli_link(canonical_executable_path(), link_path, current_home_dir());
}

#ifdef __APPLE__
void configure_macos_vulkan_env() {
    // Respect any explicit override (e.g. CI setting VK_ICD_FILENAMES=/nonexistent).
    if (std::getenv("VK_ICD_FILENAMES") != nullptr) return;

    const fs::path exe = canonical_executable_path();
    if (exe.empty()) return;
    const fs::path dir = exe.parent_path();

    std::error_code ec;
    for (const fs::path& cand : {
             dir / ".." / "Resources" / "MoltenVK_icd.json",
             dir / "lib" / "MoltenVK_icd.json",
         }) {
        if (fs::exists(cand, ec)) {
            const fs::path canon = fs::weakly_canonical(cand, ec);
            const std::string icd = (ec ? cand : canon).string();
            setenv("VK_ICD_FILENAMES", icd.c_str(), /*overwrite=*/0);
            setenv("VK_LAYER_PATH", "", /*overwrite=*/0);
            return;
        }
    }
}
#endif

CliLinkResult install_cli_link(bool force,
                               bool allow_gui_auth,
                               const fs::path& link_path) {
#ifndef __APPLE__
    (void)force;
    (void)allow_gui_auth;
    (void)link_path;
    return {false, false, "unsupported_platform",
            "install-cli is only needed for the macOS app bundle."};
#else
    const CliLinkStatus st = current_cli_link_status(link_path);
    if (st.exe_path.empty()) {
        return {false, false, "exe_not_found",
                "Could not determine the path of the running wmr executable."};
    }

    if (st.in_app_bundle) {
        if (st.location == AppLocation::Translocated ||
            st.location == AppLocation::DiskImage) {
            if (allow_gui_auth || !force) {
                return {false, false, "temporary_location",
                        "Move wmr.app to your Applications folder first; a CLI link "
                        "pointing to a disk image or temporary macOS location will break."};
            }
        } else if (st.location != AppLocation::Applications && allow_gui_auth) {
            return {false, false, "not_in_applications",
                    "Move wmr.app to /Applications or ~/Applications before installing "
                    "the CLI link from the app."};
        }
    }

    if (st.state == CliLinkState::Current) {
        return {true, false, "",
                "wmr CLI link is already installed (" + link_path.string() +
                " -> " + st.exe_path.string() + ")."};
    }

    if (st.state == CliLinkState::Conflict && !force) {
        return {false, false, "conflict",
                link_path.string() + " already exists and does not point to wmr.app" +
                (allow_gui_auth ? "." : " (pass --force to replace it).")};
    }

    // Try direct filesystem update first (no admin prompt if user-writable).
    std::error_code ec;
    fs::create_directories(link_path.parent_path(), ec);
    if (!ec) {
        if (st.state != CliLinkState::NotInstalled) {
            fs::remove(link_path, ec);
        }
    }
    if (!ec) {
        fs::create_symlink(st.exe_path, link_path, ec);
    }
    if (!ec) {
        return {true, false, "",
                "Installed CLI link: " + link_path.string() +
                " -> " + st.exe_path.string()};
    }

    if (!is_permission_error(ec)) {
        return {false, false, "fs_error",
                "Failed to create " + link_path.string() + ": " + ec.message()};
    }

    const std::string exe_s = st.exe_path.string();
    const std::string link_s = link_path.string();
    const std::string dir_s = link_path.parent_path().string();

    if (!allow_gui_auth) {
        return {false, false, "permission_denied",
                "Permission denied writing " + link_s +
                ". Run with administrator privileges:\n  sudo mkdir -p " +
                sh_single_quote(dir_s) + " && sudo ln -sfn " +
                sh_single_quote(exe_s) + " " + sh_single_quote(link_s)};
    }

    if (!path_safe_for_admin_shell(exe_s) || !path_safe_for_admin_shell(link_s)) {
        return {false, false, "invalid_path", "Executable or link path contains unsupported characters."};
    }

    const std::string cmd =
        "mkdir -p " + sh_single_quote(dir_s) +
        " && ln -sfn " + sh_single_quote(exe_s) + " " + sh_single_quote(link_s);
    const AdminExecResult ar = run_macos_admin_shell(cmd);
    if (ar.ok) {
        return {true, false, "",
                "Installed CLI link: " + link_s + " -> " + exe_s};
    }
    if (ar.cancelled) {
        return {false, true, "cancelled", "Administrator prompt cancelled."};
    }
    return {false, false, "admin_failed", ar.err};
#endif
}

CliLinkResult uninstall_cli_link(bool force,
                                 bool allow_gui_auth,
                                 const fs::path& link_path) {
#ifndef __APPLE__
    (void)force;
    (void)allow_gui_auth;
    (void)link_path;
    return {false, false, "unsupported_platform",
            "uninstall-cli is only needed for the macOS app bundle."};
#else
    const CliLinkStatus st = current_cli_link_status(link_path);
    if (st.state == CliLinkState::NotInstalled) {
        return {true, false, "", "wmr CLI link is not installed."};
    }

    if (st.state == CliLinkState::Conflict && !force) {
        return {false, false, "conflict",
                link_path.string() + " does not point to wmr.app; refusing to remove it" +
                (allow_gui_auth ? "." : " (pass --force to remove it anyway).")};
    }

    std::error_code ec;
    fs::remove(link_path, ec);
    if (!ec) {
        return {true, false, "", "Removed CLI link: " + link_path.string()};
    }

    if (!is_permission_error(ec)) {
        return {false, false, "fs_error",
                "Failed to remove " + link_path.string() + ": " + ec.message()};
    }

    const std::string link_s = link_path.string();
    if (!allow_gui_auth) {
        return {false, false, "permission_denied",
                "Permission denied removing " + link_s +
                ". Run with administrator privileges:\n  sudo rm -f " +
                sh_single_quote(link_s)};
    }

    if (!path_safe_for_admin_shell(link_s)) {
        return {false, false, "invalid_path", "Link path contains unsupported characters."};
    }

    const AdminExecResult ar = run_macos_admin_shell("rm -f " + sh_single_quote(link_s));
    if (ar.ok) {
        return {true, false, "", "Removed CLI link: " + link_s};
    }
    if (ar.cancelled) {
        return {false, true, "cancelled", "Administrator prompt cancelled."};
    }
    return {false, false, "admin_failed", ar.err};
#endif
}

}  // namespace wmr
