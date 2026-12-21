#include <catch2/catch_test_macros.hpp>

#include "core/macos_bundle.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

using namespace wmr;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path dir;
    TempDir() {
        static int seq = 0;
        const auto ns = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() /
              ("wmr_bundle_test_" + std::to_string(getpid()) + "_" +
               std::to_string(++seq) + "_" + std::to_string(ns));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p);
    f << "x";
}

}  // namespace

TEST_CASE("is_app_bundle_exe and app_bundle_path detect .app bundle executables", "[macos-bundle]") {
    const fs::path bundled = "/Applications/wmr.app/Contents/MacOS/wmr";
    REQUIRE(is_app_bundle_exe(bundled));
    REQUIRE(app_bundle_path(bundled) == fs::path("/Applications/wmr.app"));
    REQUIRE(is_wmr_bundle_target(bundled));

    REQUIRE_FALSE(is_app_bundle_exe("/usr/local/bin/wmr"));
    REQUIRE(app_bundle_path("/usr/local/bin/wmr").empty());
    REQUIRE_FALSE(is_app_bundle_exe("/Applications/wmr/Contents/MacOS/wmr"));
    REQUIRE_FALSE(is_app_bundle_exe("/Applications/wmr.app/Contents/Resources/wmr"));
    REQUIRE_FALSE(is_wmr_bundle_target("/Applications/Other.app/Contents/MacOS/other"));
}

TEST_CASE("classify_app_location distinguishes Applications, DiskImage, Translocated, Other", "[macos-bundle]") {
    const fs::path home = "/Users/alice";
    REQUIRE(classify_app_location("/Applications/wmr.app", home) == AppLocation::Applications);
    REQUIRE(classify_app_location("/Applications/Tools/wmr.app", home) == AppLocation::Applications);
    REQUIRE(classify_app_location("/Users/alice/Applications/wmr.app", home) == AppLocation::Applications);

    // Prefix collision guard: /ApplicationsExtra is NOT /Applications.
    REQUIRE(classify_app_location("/ApplicationsExtra/wmr.app", home) == AppLocation::Other);

    REQUIRE(classify_app_location("/Volumes/wmr/wmr.app", home) == AppLocation::DiskImage);
    REQUIRE(classify_app_location(
                "/private/var/folders/ab/cd/T/AppTranslocation/1234-5678/d/wmr.app", home)
            == AppLocation::Translocated);
    REQUIRE(classify_app_location("/Users/alice/Downloads/wmr.app", home) == AppLocation::Other);
}

#ifndef _WIN32
TEST_CASE("inspect_cli_link reports NotInstalled, Current, Outdated, Broken, and Conflict", "[macos-bundle]") {
    TempDir tmp;
    const fs::path exe_a = tmp.dir / "Applications" / "wmr.app" / "Contents" / "MacOS" / "wmr";
    const fs::path exe_b = tmp.dir / "Old" / "wmr.app" / "Contents" / "MacOS" / "wmr";
    const fs::path other_exe = tmp.dir / "other" / "tool";
    const fs::path link = tmp.dir / "bin" / "wmr";
    touch(exe_a);
    touch(exe_b);
    touch(other_exe);
    fs::create_directories(link.parent_path());

    // 1. NotInstalled
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.in_app_bundle);
        REQUIRE(st.location == AppLocation::Applications);
        REQUIRE(st.state == CliLinkState::NotInstalled);
    }

    // 2. Current
    fs::create_symlink(exe_a, link);
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.state == CliLinkState::Current);
    }

    // 3. Outdated (points to another existing wmr.app)
    fs::remove(link);
    fs::create_symlink(exe_b, link);
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.state == CliLinkState::Outdated);
        REQUIRE(st.current_target == exe_b);
    }

    // 4. Broken (dangling symlink to a vanished wmr.app)
    fs::remove(exe_b);
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.state == CliLinkState::Broken);
    }

    // 5. Conflict (symlink to unrelated tool)
    fs::remove(link);
    fs::create_symlink(other_exe, link);
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.state == CliLinkState::Conflict);
    }

    // 6. Conflict (regular file at link_path)
    fs::remove(link);
    touch(link);
    {
        const auto st = inspect_cli_link(exe_a, link, tmp.dir);
        REQUIRE(st.state == CliLinkState::Conflict);
    }
}
#endif
