#pragma once

// Content-based watermark geometry detection for the STILL-image path (the Gemini
// 3.5+/3.6 small 36px diamond). This is the still analog of video/geometry_detector,
// adapted for the single-image reality:
//
//   video uses a blind multi-frame corner scan, which works because it aggregates
//   ~12 frames for temporal consistency (the static mark wins over transient content).
//   A single busy still has no such advantage: a faint mark (NCC ~0.48) can be beaten
//   by corner content (~0.51-0.54) in a blind scan. So the still search is ANCHORED
//   on the model-predicted position first (the model is usually within ~20 px), then
//   widened to the corner only if the anchored hit is not trusted.
//
// Pure logic only: depends on OpenCV + core/types.hpp + video/geometry_detector.hpp
// (itself pure OpenCV). It must NOT pull FFmpeg, so it links into the test exe.
// Callers (WatermarkEngine) supply the alpha template + the grayscale frame.

#include <opencv2/core.hpp>

#include <optional>
#include <string>

#include "core/types.hpp"
#include "video/geometry_detector.hpp"  // detect_geometry_in_frames, decide_auto_geometry

namespace wmr {

// Min |NCC| for a candidate geometry to count as a detection (same as video/NotebookLM).
inline constexpr float kStillMinConfidence = 0.45f;
// A raw (off-table) detection must clear this to override the model, so a busy-corner
// false positive cannot regress an image that already works. 0.75: above the measured
// CONTENT look-alike range for the small templates (0.60-0.73, sparkle-shaped poster
// art on paintings/regen outputs) and below every real raw mark measured (0.77-1.00);
// faint real marks at known geometries are covered by the (much lower) snapped bar
// instead. Higher than video's kAutoOverrideRawScore (0.60): stills get one frame,
// video aggregates ~12.
inline constexpr float kStillHighConfidence = 0.75f;
// Half-width of the anchored search window around the model-predicted top-left.
// Covers the observed model error (~16-20 px for Gemini 3.6 at 896x1200) with margin.
inline constexpr int kStillAnchorPad = 40;

// Pass 2: the visibility-weighted search (see still_geometry.cpp). Runs only when
// the plain suppressed-NCC search finds nothing trusted, and its hit must snap to
// a calibrated preset AND clear this bar (no raw/off-table path: the weighting
// amplifies content, so its false-positive level is higher than the plain NCC —
// measured 0.73 on an unwatermarked poster vs winners 0.76-0.88 — and only the
// preset-snap position gate makes it safe).
inline constexpr float kStillWeightedMinConfidence = 0.60f;
// Median kernel for the pass-2 background/carry estimate. Bigger than pass 1's 21
// so a 96px mark's core survives the estimate; validated on the Gemini 3.8 2K set.
inline constexpr int kStillWeightedKernel = 41;
// Minimum weight mass (as a fraction of the template footprint) for a valid
// weighted score: a window that sits almost entirely on near-white content has no
// mark-visible background, and the weighted cosine degenerates there (denominator
// ~0). Measured mass at true positions: 0.36-0.70; all-white windows ~0.
inline constexpr float kStillWeightedMinMass = 0.05f;

struct StillGeometryHit {
    cv::Rect rect;        // detected bbox in full-frame coords (size == winning template size)
    float score = 0.0f;   // polarity-invariant |TM_CCOEFF_NORMED| in [0,1]
    int template_index = -1;  // index into the caller-supplied templates vector
};

// A calibrated known watermark geometry for a resolution tier. The continuous model
// (v2_small_config_from_dims) is the fallback for uncalibrated resolutions; these
// entries pin exact measured geometries, and let a faint mark be trusted via the
// snap gate once its position is recognized as a known geometry.
struct StillPreset {
    const char* name;
    int min_short;        // short-side pixel range this preset covers
    int max_short;
    int margin_right;
    int margin_bottom;
    int logo_size;
};

// The calibrated table. Gemini 3.6 Flash portrait ~1k (896x1200): the small diamond
// is 48px (NOT 36px like Gemini 3.5 stills), at margin (96,96) -> top-left (752,1056),
// the mark's true edge. Gemini 3.6 / Nano Banana 3 large outputs (1440p, 16:9 2720x1530,
// 2400x1792): 48px at margin (96,96). Gemini 3.8 Flash 2K portrait (~1.7k short side,
// 1696x2528 and 1728x2462 measured): the LARGE 96px diamond at margin (192,192) — the
// same geometry as the V2-large model, pinned here so a content-collided fusion gate can
// be bypassed via the snap trust. Grow as more fixtures arrive; the model stays the fallback.
inline constexpr StillPreset kStillPresets[] = {
    { "gemini36-portrait", 800, 1050, 96, 96, 48 },
    { "gemini36-large", 1440, 1900, 96, 96, 48 },
    { "gemini38-2k-portrait", 1600, 1800, 192, 192, 96 },
};

// The valid preset names, for CLI help / validation (kept in sync with kStillPresets).
inline constexpr const char* kStillPresetNames[] = {
    "gemini36-portrait",
    "gemini36-large",
    "gemini38-2k-portrait",
};

struct StillGeometryOverride {
    std::optional<cv::Rect> rect;       // --rect x,y,w,h
    std::optional<std::string> preset;  // --geo-preset <name>
    bool no_auto_geometry = false;      // --no-auto-geometry
};

struct StillResolvedGeometry {
    WatermarkPosition pos;
    std::string source;   // "rect" | "preset" | "auto/snapped" | "auto/raw" | "model"
    float score = 0.0f;
    int template_index = -1;  // which template matched (auto path); -1 otherwise
};

// Look up a named preset (exact name match). For --geo-preset.
std::optional<StillPreset> find_preset(const std::string& name);

// Snap a detected rect to the nearest calibrated preset whose short-side range
// matches the image and whose logo size matches the detected size, by center L1
// within tol_px. Returns nullopt when no preset matches.
std::optional<StillPreset> snap_still_to_known(const cv::Rect& detected, int W, int H,
                                               int tol_px = 40);

// Build a WatermarkPosition from a manual/detected rect. logo_size is fixed at 36 for
// the V2 small path (no nearest-width gate needed, unlike the video version).
WatermarkPosition rect_to_still_position(const cv::Rect& rect, int W, int H,
                                         int logo_size = 36);

// The hybrid search. (1) Anchored +/-kStillAnchorPad around model_anchor — the common
// case where the model is approximately right. If that hit is not trusted (neither a
// preset snap nor a high enough raw score), (2) widen to the bottom-right corner
// window (max(0,W-320) x max(0,H-320)) and gate the raw result. Returns nullopt when
// nothing clears the bar (caller falls back to the model). `alpha_templates_8u` is the
// set of candidate diamond sizes (e.g. {36px Gemini 3.5, 48px Gemini 3.6}); the winner
// is reported via StillGeometryHit::template_index so the caller uses the matched-size
// alpha for removal. CV_8UC1.
//
// NOTE: this match is polarity-invariant (max(|mx|,|mn|)), but NccDetector's stage-1
// spatial NCC is MAX-only, so a dark-on-bright mark localized here can still be
// rejected by the downstream fusion. Bright marks (the common case) confirm fine.
std::optional<StillGeometryHit> locate_still_watermark_hybrid(
    const cv::Mat& gray_frame,
    const std::vector<cv::Mat>& alpha_templates_8u,
    cv::Point model_anchor,
    int W, int H,
    float min_confidence = kStillMinConfidence,
    float high_confidence = kStillHighConfidence);

// Pure precedence chokepoint: --rect > --geo-preset > hybrid auto-detect > model.
// Takes the candidate alpha templates + the model position; the engine wraps it to
// supply the templates + grayscale + model anchor. The resolved pos.logo_size is the
// actual mark width (rect width, preset logo_size, or matched template size) so the
// caller picks the right-size removal alpha.
StillResolvedGeometry resolve_still_geometry(
    const cv::Mat& gray_frame,
    const std::vector<cv::Mat>& alpha_templates_8u,
    const WatermarkPosition& model_pos,
    int W, int H,
    const StillGeometryOverride& override);

} // namespace wmr
