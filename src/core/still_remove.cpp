#include "core/still_remove.hpp"
#include "core/blend_modes.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <vector>

#include "metadata/provenance.hpp"

namespace wmr {

std::optional<cv::Rect> parse_rect(const std::string& s) {
    // MOVED VERBATIM from cli_app.cpp:83-94 (format + non-negativity check;
    // per-image bounds are checked by callers that know the image size).
    if (s.empty()) return std::nullopt;
    int x, y, w, h;
    char sep1, sep2, sep3;
    std::istringstream ss(s);
    if (ss >> x >> sep1 >> y >> sep2 >> w >> sep3 >> h &&
        sep1 == ',' && sep2 == ',' && sep3 == ',' &&
        x >= 0 && y >= 0 && w > 0 && h > 0) {
        return cv::Rect(x, y, w, h);
    }
    return std::nullopt;
}

bool resolve_inpaint_config(const StillRemoveOptions& o, InpaintConfig& out) {
    // MOVED from cli_app.cpp:63-79, CliOptions -> StillRemoveOptions.
    out.strength = o.denoise_strength_pct / 100.0f;
    out.radius = o.denoise_radius;
    out.sigma = o.denoise_sigma;
    out.padding = 32;
    const std::string& m = o.denoise_method;
    if (m == "off")  return false;
    if (m == "soft") { out.method = InpaintMethod::Gaussian;      return true; }
    if (m == "ns")   { out.method = InpaintMethod::NavierStokes; return true; }
    if (m == "telea"){ out.method = InpaintMethod::Telea;         return true; }
#ifdef WMR_AI_DENOISE
    if (m == "ai")   { out.method = InpaintMethod::AiDenoise;     return true; }
#endif
    out.method = InpaintMethod::Gaussian;  // unreachable (validated input)
    return true;
}

bool write_still_output(const std::filesystem::path& path, const cv::Mat& image,
                        bool keep_provenance) {
    // MOVED from the identical tails cli_app.cpp:415-442 / batch_processor.cpp:189-217.
    // (Behavior note: the CLI single-image tail previously matched extensions
    // case-sensitively; an uppercase-extension -o now gets the explicit codec
    // params - batch parity.)
    auto parent = path.parent_path();
    if (!parent.empty() && !std::filesystem::exists(parent))
        std::filesystem::create_directories(parent);
    std::vector<int> params;
    std::string ext = path.extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(c));
    if (ext == ".jpg" || ext == ".jpeg")      params = {cv::IMWRITE_JPEG_QUALITY, 100};
    else if (ext == ".png")                   params = {cv::IMWRITE_PNG_COMPRESSION, 6};
    else if (ext == ".webp")                  params = {cv::IMWRITE_WEBP_QUALITY, 101};
    if (!cv::imwrite(path.string(), image, params)) return false;
    if (!keep_provenance) {
        auto pr = wmr::provenance::post_write_provenance_strip(path.string(),
                                                               /*keep_standard=*/true);
        if (pr.rewritten && pr.items_removed > 0)
            spdlog::info("Stripped {} provenance item(s) from output", pr.items_removed);
    }
    return true;
}

SeamMetrics measure_watermark_seam(const cv::Mat& image, cv::Point pos,
                                   const cv::Mat& alpha) {
    SeamMetrics m;
    if (image.empty() || alpha.empty()) return m;
    const int S_w = alpha.cols;
    const int S_h = alpha.rows;
    const cv::Rect roi_rect(pos.x, pos.y, S_w, S_h);
    const cv::Rect bounds(0, 0, image.cols, image.rows);
    const cv::Rect clipped = roi_rect & bounds;
    if (clipped.width < 4 || clipped.height < 4) return m;

    const cv::Rect alpha_sub(clipped.x - pos.x, clipped.y - pos.y,
                             clipped.width, clipped.height);
    const cv::Mat alpha_roi = alpha(alpha_sub);

    cv::Mat gray;
    if (image.channels() >= 3) {
        cv::cvtColor(image(clipped), gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = image(clipped).clone();
    }
    cv::Mat gray_f;
    gray.convertTo(gray_f, CV_32F);

    if (gray_f.cols == alpha_roi.cols && gray_f.rows == alpha_roi.rows) {
        cv::Mat r_ncc;
        cv::matchTemplate(gray_f, alpha_roi, r_ncc, cv::TM_CCOEFF_NORMED);
        if (!r_ncc.empty()) {
            const float v = r_ncc.at<float>(0, 0);
            if (std::isfinite(v)) m.spatial_ncc = v;
        }
    }

    cv::Mat gx, gy, agx, agy, agmag;
    cv::Sobel(gray_f, gx, CV_32F, 1, 0, 3);
    cv::Sobel(gray_f, gy, CV_32F, 0, 1, 3);
    cv::Sobel(alpha_roi, agx, CV_32F, 1, 0, 3);
    cv::Sobel(alpha_roi, agy, CV_32F, 0, 1, 3);
    cv::magnitude(agx, agy, agmag);

    double dot_sum = 0.0;
    double abs_sum = 0.0;
    double w_sum = 0.0;
    for (int r = 0; r < alpha_roi.rows; ++r) {
        const float* gx_p = gx.ptr<float>(r);
        const float* gy_p = gy.ptr<float>(r);
        const float* agx_p = agx.ptr<float>(r);
        const float* agy_p = agy.ptr<float>(r);
        const float* am_p = agmag.ptr<float>(r);
        for (int c = 0; c < alpha_roi.cols; ++c) {
            const float am = am_p[c];
            if (am < 0.08f) continue;
            const float proj = (gx_p[c] * agx_p[c] + gy_p[c] * agy_p[c]) / am;
            dot_sum += static_cast<double>(proj) * am;
            abs_sum += static_cast<double>(std::fabs(proj)) * am;
            w_sum += am;
        }
    }
    if (w_sum > 1e-6) {
        m.g_dot = dot_sum / w_sum;
        m.g_abs = abs_sum / w_sum;
    }
    return m;
}

cv::Mat compose_multipass_alpha(const cv::Mat& alpha, float k) {
    CV_Assert(!alpha.empty() && alpha.type() == CV_32FC1);
    if (std::fabs(k - 1.0f) < 1e-4f) return alpha.clone();
    cv::Mat out(alpha.size(), CV_32FC1);
    for (int r = 0; r < alpha.rows; ++r) {
        const float* src = alpha.ptr<float>(r);
        float* dst = out.ptr<float>(r);
        for (int c = 0; c < alpha.cols; ++c) {
            const float a = std::clamp(src[c], 0.0f, 0.99f);
            dst[c] = (a <= 0.0f) ? 0.0f : (1.0f - std::pow(1.0f - a, k));
        }
    }
    return out;
}

MultiPassOutcome remove_still_multipass(cv::Mat& image, cv::Point pos,
                                        const cv::Mat& alpha,
                                        const MultiPassConfig& cfg) {
    MultiPassOutcome out;
    if (image.empty() || alpha.empty()) return out;

    if (image.channels() == 4) {
        cv::cvtColor(image, image, cv::COLOR_BGRA2BGR);
    } else if (image.channels() == 1) {
        cv::cvtColor(image, image, cv::COLOR_GRAY2BGR);
    }

    // Work on a padded local ROI so speculative passes + rollback never clone
    // the full-resolution image (a 4K/12MP frame stays untouched outside ROI).
    constexpr int kPad = 24;
    cv::Rect pad_rect(pos.x - kPad, pos.y - kPad,
                      alpha.cols + 2 * kPad, alpha.rows + 2 * kPad);
    pad_rect &= cv::Rect(0, 0, image.cols, image.rows);
    if (pad_rect.width < 4 || pad_rect.height < 4) return out;

    const cv::Point local_pos(pos.x - pad_rect.x, pos.y - pad_rect.y);
    const cv::Mat orig_roi = image(pad_rect).clone();
    out.before = measure_watermark_seam(orig_roi, local_pos, alpha);

    // Pass 1 (always runs; byte-identical to single-pass remove_watermark_alpha_blend).
    cv::Mat best_roi = orig_roi.clone();
    remove_watermark_alpha_blend(best_roi, alpha, local_pos, 255.0f);
    SeamMetrics m_cur = measure_watermark_seam(best_roi, local_pos, alpha);

    int passes = 1;
    float eff_k = 1.0f;
    std::optional<SeamMetrics> m_overshoot;

    if (cfg.enabled && cfg.max_passes > 1) {
        // Integer pass loop with automatic rollback:
        // Repeated watermarks leave a strong positive directional edge gradient
        // (g_dot >= 20) along the diamond contour after pass 1. We speculatively
        // evaluate pass p+1 via exact float-composed alpha_k = 1 - (1 - alpha)^k
        // (avoiding compounded 8-bit quantization) and accept it only when seam
        // roughness (g_abs) drops by >= 15% without flipping deeply negative.
        constexpr double kMinPositiveGDot = 20.0;
        while (passes < cfg.max_passes) {
            if (m_cur.g_dot < kMinPositiveGDot) break;

            const int next_p = passes + 1;
            cv::Mat cand_roi = orig_roi.clone();
            const cv::Mat alpha_k = compose_multipass_alpha(alpha, static_cast<float>(next_p));
            remove_watermark_alpha_blend(cand_roi, alpha_k, local_pos, 255.0f);
            const SeamMetrics m_cand = measure_watermark_seam(cand_roi, local_pos, alpha);

            const bool improves = (m_cand.g_abs < m_cur.g_abs * 0.85) &&
                                  (m_cand.g_dot > -0.5 * m_cur.g_dot);
            if (improves) {
                best_roi = std::move(cand_roi);
                m_cur = m_cand;
                passes = next_p;
                eff_k = static_cast<float>(passes);
            } else {
                out.rolled_back = true;
                m_overshoot = m_cand;
                spdlog::debug("Multi-pass: pass {} overshot/degraded "
                              "(g_dot {:.1f} -> {:.1f}, |g| {:.1f} -> {:.1f}), rolling back",
                              next_p, m_cur.g_dot, m_cand.g_dot, m_cur.g_abs, m_cand.g_abs);
                break;
            }
        }

        // Fractional refinement after a positive->negative straddle rollback:
        // Diffusion-re-encoded underlying watermarks (e.g. Nano Banana 3 multi-edit
        // workflows) often accumulate a non-integer effective opacity (such as ~2.15x
        // or ~2.35x). Sweep k between passes and passes+1 to zero out the remaining
        // brightness lift without overshooting into a dark hole.
        if (out.rolled_back && m_overshoot.has_value()) {
            const bool multi_straddle =
                (passes >= 2 && m_cur.g_dot > 15.0 && m_overshoot->g_dot < -15.0);
            const bool partial_second =
                (passes == 1 && m_cur.g_dot > 60.0 && m_cur.spatial_ncc > 0.35f &&
                 m_overshoot->g_dot < -30.0);
            if (multi_straddle || partial_second) {
                const int steps = multi_straddle ? 18 : 9;
                const float step_sz = multi_straddle ? 0.05f : 0.10f;
                const double min_drop_ratio = multi_straddle ? 0.90 : 0.70;

                float best_k = eff_k;
                double best_g_abs = m_cur.g_abs;
                cv::Mat frac_best_roi;
                SeamMetrics frac_best_m = m_cur;

                for (int s = 1; s <= steps; ++s) {
                    const float k = static_cast<float>(passes) + step_sz * static_cast<float>(s);
                    cv::Mat cand_roi = orig_roi.clone();
                    const cv::Mat alpha_k = compose_multipass_alpha(alpha, k);
                    remove_watermark_alpha_blend(cand_roi, alpha_k, local_pos, 255.0f);
                    const SeamMetrics mc = measure_watermark_seam(cand_roi, local_pos, alpha);
                    if (mc.g_dot < -5.0) break;  // crossed zero; stop before darkening interior
                    if (mc.g_abs < best_g_abs) {
                        best_g_abs = mc.g_abs;
                        best_k = k;
                        frac_best_roi = std::move(cand_roi);
                        frac_best_m = mc;
                    }
                }
                if (!frac_best_roi.empty() && best_g_abs < m_cur.g_abs * min_drop_ratio) {
                    best_roi = std::move(frac_best_roi);
                    m_cur = frac_best_m;
                    eff_k = best_k;
                }
            }
        }

        // Residual artifact detection & cleanup (ONLY when multi-pass ran):
        // A diffusion-re-encoded underlying mark has a slightly softer edge than the
        // crisp alpha template, leaving a 1-2px boundary halo after optimal alpha
        // reversal. Repair only gated residual pixels on a narrow feathered ring;
        // exact crisp synthetic stacks (0 gated pixels) remain untouched, and a
        // seam-roughness guard prevents cleanup from ever worsening the boundary.
        if (cfg.cleanup_residual && eff_k > 1.05f) {
            cv::Mat clean_roi = best_roi.clone();
            EdgeCleanupConfig ec;
            ec.ring_radius = 2;
            ec.residual_thresh = 8.0;
            ec.inpaint_radius = 3;
            ec.strength = 1.0f;
            ec.feather = true;
            inpaint_diamond_edges(clean_roi,
                                  cv::Rect(local_pos.x, local_pos.y, alpha.cols, alpha.rows),
                                  alpha, ec);
            cv::Mat diff;
            cv::absdiff(best_roi, clean_roi, diff);
            cv::Mat diff_gray;
            cv::cvtColor(diff, diff_gray, cv::COLOR_BGR2GRAY);
            if (cv::countNonZero(diff_gray) > 0) {
                const SeamMetrics m_clean = measure_watermark_seam(clean_roi, local_pos, alpha);
                if (m_clean.g_abs <= m_cur.g_abs * 1.02) {
                    best_roi = std::move(clean_roi);
                    m_cur = m_clean;
                    out.residual_cleaned = true;
                }
            }
        }
    }

    best_roi.copyTo(image(pad_rect));
    out.passes = passes;
    out.effective_passes = eff_k;
    out.after = m_cur;
    return out;
}

DetectionResult detect_v1_still(const WatermarkEngine& engine,
                                const cv::Mat& image,
                                std::optional<WatermarkSize> force_size,
                                bool enable_snap) {
    auto det = engine.detect_watermark(image, force_size, std::nullopt, nullptr,
                                       WatermarkVariant::V1, enable_snap);
    // Ultra-wide / ultra-tall banners (e.g. 4096x1024 Nano Banana 3): one side
    // exceeds 1024 while the other is <= 1024, so get_watermark_size picks Small
    // (48px @ 32,32) even when Google stamped the 96px Large V1 mark at (64,64).
    if (!det.detected && !force_size.has_value() &&
        get_watermark_size(image.cols, image.rows) == WatermarkSize::Small &&
        std::max(image.cols, image.rows) > 1024 &&
        std::min(image.cols, image.rows) >= 256) {
        auto det_large = engine.detect_watermark(image, WatermarkSize::Large,
                                                 std::nullopt, nullptr,
                                                 WatermarkVariant::V1, enable_snap);
        if (det_large.detected || det_large.confidence > det.confidence) {
            return det_large;
        }
    }
    return det;
}

StillRemoveOutcome remove_still(WatermarkEngine& engine, cv::Mat& image,
                                const StillRemoveOptions& o) {
    // MOVED from cli_app.cpp:194-309 (the AutoRemove visible block), with the
    // bool-returning try_remove changed to return the successful DetectionResult
    // so the outcome can carry bbox/score. The dead `return 2` branch
    // (cli_app.cpp:302-307, always-true else-if) is NOT carried over.
    StillRemoveOutcome out;
    try {
        if (image.empty()) {
            // The engine is silent on an empty Mat (no throw, nothing detected);
            // the shared policy reports it as a failure, not "no watermark".
            out.outcome = StillOutcome::Failed;
            out.error = "empty image";
            return out;
        }
        if (o.force) {
            WatermarkVariant active = o.force_variant.value_or(WatermarkVariant::V2);
            spdlog::info("Force mode: removing visible watermark ({})",
                         active == WatermarkVariant::V1 ? "V1" : "V2");
            engine.remove_watermark(image, o.force_size, o.force_variant);
            out.outcome = StillOutcome::Removed;
            out.forced = true;
            out.passes = 1;
            out.effective_passes = 1.0f;
            out.variant = active == WatermarkVariant::V1 ? "V1" : "V2";
            return out;
        }

        const bool explicit_override =
            o.geometry.rect.has_value() || o.geometry.preset.has_value();
        const WatermarkSize sz =
            o.force_size.value_or(get_watermark_size(image.cols, image.rows));

        WatermarkEngine::StillResolveResult resolved;  // defaults: pos=nullopt, source="model"
        resolved = engine.resolve_still_geometry(image, WatermarkVariant::V2, sz,
                                                 o.geometry);

        auto try_remove = [&](WatermarkVariant v,
                              std::optional<WatermarkPosition> force_pos,
                              const cv::Mat* alpha_override)
            -> std::optional<DetectionResult> {
            const bool snap = !explicit_override && (
                force_pos.has_value() ||
                (v == WatermarkVariant::V2 && sz == WatermarkSize::Small));
            DetectionResult detection;
            if (v == WatermarkVariant::V1 && !force_pos.has_value() && !alpha_override) {
                detection = detect_v1_still(engine, image, o.force_size, snap);
            } else {
                detection = engine.detect_watermark(image, o.force_size, force_pos,
                                                    alpha_override, v, snap);
            }
            if (!detection.detected) {
                const bool vouched = force_pos.has_value() &&
                    (explicit_override ||
                     (resolved.trusted && detection.spatial_score >= 0.0f));
                if (!vouched) return std::nullopt;
                if (explicit_override) {
                    spdlog::info("Removing at overridden position "
                                 "(confidence {:.1f}% below the detection gate)",
                                 detection.confidence * 100.0f);
                } else {
                    spdlog::info("Removing at auto-detected position "
                                 "(fusion confidence {:.1f}% below the gate; "
                                 "geometry search: {}, NCC {:.2f})",
                                 detection.confidence * 100.0f,
                                 resolved.source, resolved.score);
                }
            } else {
                spdlog::info("Visible watermark detected ({:.1f}%, {}) at ({},{}) size={}, removing...",
                             detection.confidence * 100.0f,
                             v == WatermarkVariant::V1 ? "V1" : "V2",
                             detection.region.x, detection.region.y, detection.region.width);
            }
            const cv::Mat& alpha = alpha_override ? *alpha_override
                                                  : engine.get_still_alpha(detection.size, v);
            InpaintConfig icfg;
            const bool user_denoise = resolve_inpaint_config(o, icfg);

            MultiPassConfig mp_cfg;
            mp_cfg.enabled = o.auto_multipass;
            mp_cfg.max_passes = std::max(1, o.max_passes);
            // When the user explicitly requested --denoise, defer residual cleanup
            // to their chosen method; otherwise let multi-pass clean edge halos.
            mp_cfg.cleanup_residual = !user_denoise && o.auto_residual_cleanup;

            const MultiPassOutcome mp = remove_still_multipass(
                image, cv::Point(detection.region.x, detection.region.y), alpha, mp_cfg);

            if (mp.effective_passes > 1.05f) {
                spdlog::info("Multi-pass removal: {} pass(es) (effective {:.2f}x{}{})",
                             mp.passes, mp.effective_passes,
                             mp.rolled_back ? ", rolled back overshoot" : "",
                             mp.residual_cleaned ? ", cleaned residual halo" : "");
            }

            if (user_denoise) {
                engine.cleanup_detected_residual(image, detection, icfg, &alpha);
            }
            out.variant = v == WatermarkVariant::V1 ? "V1" : "V2";
            out.passes = mp.passes;
            out.effective_passes = mp.effective_passes;
            out.rolled_back = mp.rolled_back;
            out.residual_cleaned = mp.residual_cleaned;
            return detection;
        };

        WatermarkVariant primary = o.force_variant.value_or(WatermarkVariant::V2);
        const bool is_v2 = (primary == WatermarkVariant::V2);
        auto hit = try_remove(primary, is_v2 ? resolved.pos : std::nullopt,
                              is_v2 ? resolved.alpha : nullptr);
        if (!hit && o.try_v1_fallback && primary == WatermarkVariant::V2) {
            spdlog::info("V2 profile not detected — retrying with legacy V1");
            hit = try_remove(WatermarkVariant::V1, std::nullopt, nullptr);
        }
        if (!hit) {
            spdlog::debug("No visible watermark detected");
            return out;  // NoWatermark
        }
        out.outcome = StillOutcome::Removed;
        out.bbox = hit->region;
        out.score = hit->confidence;
        out.geometry_source = resolved.source;
        return out;
    } catch (const std::exception& e) {
        out = StillRemoveOutcome{};
        out.outcome = StillOutcome::Failed;
        out.error = e.what();
        return out;
    } catch (...) {
        out = StillRemoveOutcome{};
        out.outcome = StillOutcome::Failed;
        out.error = "unknown error";
        return out;
    }
}

} // namespace wmr
