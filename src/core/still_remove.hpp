#pragma once

// The ONE copy of the still-image detect->remove policy, shared by the CLI
// single-image path, batch, and the GUI. Extracted from cli_app.cpp:194-309 and
// batch_processor.cpp:57-131 (previously duplicate copies; this is where the
// historical snap-override / fall-through leaks lived).
//
// Engine-level TU: no CliOptions, no CLI11, no cli/*.hpp, so it links into
// wmr_tests (the paths.cpp precedent). The CLI maps CliOptions ->
// StillRemoveOptions with a thin glue function (cli_app.cpp); the GUI builds
// StillRemoveOptions directly from its validated JSON options.

#include <opencv2/core.hpp>
#include <filesystem>
#include <optional>
#include <string>

#include "core/types.hpp"
#include "core/inpaint.hpp"
#include "core/watermark_engine.hpp"
#include "detection/still_geometry.hpp"

namespace wmr {

// Options for the shared still-image remove policy. Defaults mirror the CLI
// (the resolve_inpaint_config mapping): denoise off, sigma 50, strength 120%,
// radius 10. The GUI never overrides them in v1.
struct StillRemoveOptions {
    bool force = false;                             // --force
    std::optional<WatermarkSize> force_size;        // --force-small / --force-large
    std::optional<WatermarkVariant> force_variant;  // --legacy / --no-legacy
    bool try_v1_fallback = true;                    // neither legacy flag: V2 then V1
    StillGeometryOverride geometry;                 // rect / preset / no_auto_geometry
    std::string denoise_method = "off";             // off|soft|ns|telea|ai
    float denoise_sigma = 50.0f;
    float denoise_strength_pct = 120.0f;
    int denoise_radius = 10;
    bool auto_multipass = true;                     // detect & remove stacked/repeated marks
    int max_passes = 5;                             // upper bound on integer passes
    bool auto_residual_cleanup = true;              // clean boundary halo after multi-pass
};

enum class StillOutcome { Removed, NoWatermark, Failed };

struct StillRemoveOutcome {
    StillOutcome outcome = StillOutcome::NoWatermark;
    bool forced = false;                  // removal ran because force was set
    std::optional<cv::Rect> bbox;         // detection region (nullopt when nothing detected)
    float score = 0.0f;                   // detection confidence in [0,1]
    std::string geometry_source;          // rect|preset|auto/snapped|auto/raw|model; "" when force
    std::string variant;                  // "V1" | "V2"; "" when nothing ran
    std::string error;                    // non-empty iff Failed
    int passes = 0;                       // integer passes applied (1 for standard, >=2 for multi-pass)
    float effective_passes = 0.0f;        // effective k in alpha_k = 1 - (1 - alpha)^k (may be fractional)
    bool rolled_back = false;             // true if a speculative next pass overshot and was rolled back
    bool residual_cleaned = false;        // true if post-multipass residual artifact cleanup ran
};

// Pure seam / boundary metrics at a watermark position:
//   g_dot > 0  => bright diamond boundary (under-removed)
//   g_dot < 0  => dark diamond boundary (over-removed)
//   g_abs      => unsigned boundary seam roughness (minimized at optimal removal)
struct SeamMetrics {
    double g_dot = 0.0;
    double g_abs = 0.0;
    float spatial_ncc = 0.0f;
};

struct MultiPassConfig {
    bool enabled = true;
    int max_passes = 5;
    bool cleanup_residual = true;
};

struct MultiPassOutcome {
    int passes = 1;
    float effective_passes = 1.0f;
    bool rolled_back = false;
    bool residual_cleaned = false;
    SeamMetrics before;
    SeamMetrics after;
};

// Measure directional gradient seam roughness along the alpha contour at `pos`.
SeamMetrics measure_watermark_seam(const cv::Mat& image, cv::Point pos,
                                   const cv::Mat& alpha);

// Effective composite alpha for k stacked applications: 1 - (1 - alpha)^k.
cv::Mat compose_multipass_alpha(const cv::Mat& alpha, float k);

// Remove a watermark at `pos` with automated multi-pass detection, rollback of
// overshooting passes, fractional refinement for diffusion-re-encoded stacked
// marks, and feathered boundary-halo cleanup when residual artifacts remain.
// Operates IN PLACE on `image` (single-pass clean removals are untouched).
MultiPassOutcome remove_still_multipass(cv::Mat& image, cv::Point pos,
                                        const cv::Mat& alpha,
                                        const MultiPassConfig& cfg = {});

// V1 still-image detection with ultra-wide / ultra-tall banner support: tries
// the default size first, and when `force_size` is unset on a banner where one
// dimension > 1024 and the other <= 1024 (e.g. 4096x1024), also probes V1 Large
// (96px @ margin 64,64). Shared by remove_still() and `wmr detect`.
DetectionResult detect_v1_still(const WatermarkEngine& engine,
                                const cv::Mat& image,
                                std::optional<WatermarkSize> force_size,
                                bool enable_snap = false);

// Detect + remove IN PLACE (the engine convention: cv::Mat& like every
// remover). The caller clones the original first if it needs the pre-removal
// pixels. Never throws: any exception maps to Failed with the message.
StillRemoveOutcome remove_still(WatermarkEngine& engine, cv::Mat& image,
                                const StillRemoveOptions& opts);

// The shared write tail: codec params by extension (JPEG 100 / PNG 6 / WebP
// 101), then the post-write provenance strip unless keep_provenance. Returns
// false on write failure (callers map that to a failure). Callers of this TU
// must not call cv::imwrite directly.
bool write_still_output(const std::filesystem::path& path, const cv::Mat& image,
                        bool keep_provenance);

// Moved option helpers (were in cli_app.{hpp,cpp}).
// Parse a "x,y,w,h" rect string; nullopt on malformed (an empty string is
// "no rect", not an error).
std::optional<cv::Rect> parse_rect(const std::string& s);
// Resolve the residual-cleanup InpaintConfig. Returns false for "off"
// (skip cleanup entirely; reverse-blend only).
bool resolve_inpaint_config(const StillRemoveOptions& opts, InpaintConfig& out);

} // namespace wmr
