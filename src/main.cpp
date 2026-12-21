#include "cli/cli_app.hpp"

#ifdef __APPLE__
#include "core/macos_bundle.hpp"
#include <cstring>
#include <vector>
#endif

#ifdef WMR_BUILD_REGEN
#include <cstdio>   // std::fflush
#include <cstdlib>  // std::_Exit
namespace wmr { bool regenerator_was_used(); }
#endif

int main(int argc, char* argv[]) {
#ifdef __APPLE__
    // Point the Vulkan loader at the bundled MoltenVK ICD inside wmr.app (or
    // ./lib) before any Vulkan/NCNN code runs, eliminating the unsigned bash
    // wrapper script. Respects any caller-supplied VK_ICD_FILENAMES.
    wmr::configure_macos_vulkan_env();

    // macOS LaunchServices may pass a legacy "-psn_0_..." argument when
    // launching a .app bundle from Finder. Strip it so double-clicking wmr.app
    // enters the no-args GUI path cleanly instead of failing CLI option parse.
    std::vector<char*> filtered_argv;
    filtered_argv.reserve(static_cast<std::size_t>(argc) + 1);
    if (argc > 0) filtered_argv.push_back(argv[0]);
    for (int i = 1; i < argc; ++i) {
        if (argv[i] && std::strncmp(argv[i], "-psn_", 5) == 0) continue;
        filtered_argv.push_back(argv[i]);
    }
    filtered_argv.push_back(nullptr);
    argc = static_cast<int>(filtered_argv.size()) - 1;
    argv = filtered_argv.data();
#endif
    int rc = wmr::run_cli(argc, argv);
#ifdef WMR_BUILD_REGEN
    // If the regen backend (ggml/leejet stable-diffusion.cpp) was initialized this run,
    // its Metal/CUDA/Vulkan device lives in a ggml STATIC that aborts at process exit
    // (ggml-metal: GGML_ASSERT([rsets->data count] == 0) in ggml_metal_device_free,
    // called from the static vector<unique_ptr<ggml_metal_device>> destructor). The
    // leak of our Regenerator singleton doesn't cause it -- it's ggml's own teardown.
    // std::_Exit skips static destructors entirely (the standard llama.cpp/ggml
    // workaround for these Metal teardown aborts). Flush first so the saved-file +
    // log lines land. Only fires when an sd_ctx was actually created; lean /
    // regen-requested-but-no-model runs return normally.
    if (wmr::regenerator_was_used()) {
        std::fflush(nullptr);
        std::_Exit(rc);
    }
#endif
    return rc;
}
