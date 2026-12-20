#include <catch2/catch_test_macros.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <cmath>
#include <filesystem>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include "core/still_remove.hpp"
#include "core/blend_modes.hpp"

using namespace wmr;

namespace {
cv::Mat gray_with_v1_mark() {
    cv::Mat img(500, 500, CV_8UC3, cv::Scalar(90, 90, 90));
    WatermarkEngine engine;
    engine.add_watermark(img);              // V1 mark at the model position
    return img;
}
}

TEST_CASE("still-remove detects and removes an engine-added mark", "[still-remove]") {
    cv::Mat img = gray_with_v1_mark();
    WatermarkEngine engine;
    StillRemoveOutcome r = remove_still(engine, img, {});
    REQUIRE(r.outcome == StillOutcome::Removed);
    REQUIRE(r.bbox.has_value());
    REQUIRE(r.score > 0.0f);
    REQUIRE((r.variant == "V1" || r.variant == "V2"));
    REQUIRE((r.geometry_source == "model" || r.geometry_source == "auto/raw" ||
             r.geometry_source == "auto/snapped"));
}

TEST_CASE("still-remove reports NoWatermark on clean content", "[still-remove]") {
    // Busy synthetic content with no watermark: the detectors must not fire.
    cv::Mat img(500, 500, CV_8UC3);
    for (int y = 0; y < img.rows; ++y)
        for (int x = 0; x < img.cols; ++x)
            img.at<cv::Vec3b>(y, x) = {(uchar)((x * 7) % 251), (uchar)((y * 13) % 241), (uchar)((x * y) % 233)};
    WatermarkEngine engine;
    StillRemoveOutcome r = remove_still(engine, img, {});
    REQUIRE(r.outcome == StillOutcome::NoWatermark);
    REQUIRE_FALSE(r.bbox.has_value());
}

TEST_CASE("still-remove force path removes without detection", "[still-remove]") {
    cv::Mat img = gray_with_v1_mark();
    WatermarkEngine engine;
    StillRemoveOptions o; o.force = true;
    StillRemoveOutcome r = remove_still(engine, img, o);
    REQUIRE(r.outcome == StillOutcome::Removed);
    REQUIRE(r.forced);
    REQUIRE(r.geometry_source.empty());
}

TEST_CASE("still-remove maps exceptions to Failed", "[still-remove]") {
    cv::Mat empty;
    WatermarkEngine engine;
    StillRemoveOutcome r = remove_still(engine, empty, {});
    REQUIRE(r.outcome == StillOutcome::Failed);
    REQUIRE_FALSE(r.error.empty());
}

TEST_CASE("still-remove respects an explicit rect override", "[still-remove]") {
    cv::Mat img = gray_with_v1_mark();
    WatermarkEngine engine;
    // The V1 mark sits at margin (64,64) with size 96 at 500x500 (either dim <= 1024 -> 48? no:
    // V1: 48x48 if EITHER dim <= 1024 else 96x96; 500x500 -> 48 at margin (32,32)).
    // Do not hardcode: remove at a deliberately wrong-but-forced rect must still run.
    StillRemoveOptions o;
    o.geometry.rect = cv::Rect(32, 32, 48, 48);
    StillRemoveOutcome r = remove_still(engine, img, o);
    REQUIRE(r.outcome == StillOutcome::Removed);
    REQUIRE(r.geometry_source == "rect");
}

TEST_CASE("write_still_output writes decodable output", "[still-remove]") {
    cv::Mat img(20, 20, CV_8UC3, cv::Scalar(1, 2, 3));
    auto tmp = std::filesystem::temp_directory_path() / ("wmr_sr_" + std::to_string(getpid()) + ".png");
    REQUIRE(write_still_output(tmp, img, false));
    cv::Mat back = cv::imread(tmp.string());
    REQUIRE_FALSE(back.empty());
    REQUIRE(back.size() == img.size());
    std::filesystem::remove(tmp);
}

namespace {
cv::Mat textured_bg(int W, int H, cv::Scalar base) {
    cv::Mat img(H, W, CV_8UC3, base);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            int gx = x * 60 / W;
            int gy = y * 60 / H;
            int n = ((x * 5 ^ y * 3) & 0x1F) - 0x10;
            img.at<cv::Vec3b>(y, x) = cv::Vec3b(
                cv::saturate_cast<uchar>(base[0] + gx + n),
                cv::saturate_cast<uchar>(base[1] + gy + n),
                cv::saturate_cast<uchar>(base[2] + gx));
        }
    return img;
}

double patch_mad(const cv::Mat& a, const cv::Mat& b, const cv::Rect& roi) {
    cv::Mat d;
    cv::absdiff(a(roi), b(roi), d);
    cv::Scalar s = cv::mean(d);
    return (s[0] + s[1] + s[2]) / 3.0;
}
}  // namespace

TEST_CASE("still-remove auto-detects and removes stacked multi-pass watermarks (1x..4x)",
          "[still-remove][multipass]") {
    WatermarkEngine engine;
    const cv::Mat& a48 = engine.get_v2_diamond_alpha_48_still();
    const int W = 1200, H = 900;
    const cv::Point pos(W - 96 - 48, H - 96 - 48);
    const cv::Rect roi(pos.x, pos.y, 48, 48);

    for (int true_k : {1, 2, 3, 4}) {
        DYNAMIC_SECTION("stacked passes = " << true_k) {
            cv::Mat orig = textured_bg(W, H, cv::Scalar(70, 90, 110));
            cv::Mat wm = orig.clone();
            for (int i = 0; i < true_k; ++i)
                add_watermark_alpha_blend(wm, a48, pos, 255.0f);

            StillRemoveOutcome r = remove_still(engine, wm, {});
            CAPTURE(true_k, r.passes, r.effective_passes, r.rolled_back, r.residual_cleaned);
            REQUIRE(r.outcome == StillOutcome::Removed);
            CHECK(r.passes == true_k);
            CHECK(std::fabs(r.effective_passes - static_cast<float>(true_k)) < 0.15f);
            CHECK(patch_mad(orig, wm, roi) < 1.5);
            if (true_k == 1) {
                CHECK_FALSE(r.residual_cleaned);
            }
        }
    }
}

TEST_CASE("still-remove handles fractional partial second watermark (1.5x) via rollback + refinement",
          "[still-remove][multipass]") {
    WatermarkEngine engine;
    const cv::Mat& a48 = engine.get_v2_diamond_alpha_48_still();
    const int W = 1200, H = 900;
    const cv::Point pos(W - 96 - 48, H - 96 - 48);
    const cv::Rect roi(pos.x, pos.y, 48, 48);

    cv::Mat orig = textured_bg(W, H, cv::Scalar(65, 85, 105));
    cv::Mat wm = orig.clone();
    const cv::Mat a_15 = compose_multipass_alpha(a48, 1.5f);
    add_watermark_alpha_blend(wm, a_15, pos, 255.0f);

    StillRemoveOutcome r = remove_still(engine, wm, {});
    CAPTURE(r.passes, r.effective_passes, r.rolled_back, r.residual_cleaned);
    REQUIRE(r.outcome == StillOutcome::Removed);
    CHECK(r.rolled_back);
    CHECK(r.effective_passes >= 1.3f);
    CHECK(r.effective_passes <= 1.7f);
    CHECK(patch_mad(orig, wm, roi) < 2.0);
}

TEST_CASE("still-remove cleans residual halo from diffusion-softened underlying watermark",
          "[still-remove][multipass]") {
    WatermarkEngine engine;
    const cv::Mat& a48 = engine.get_v2_diamond_alpha_48_still();
    const int W = 1200, H = 900;
    const cv::Point pos(W - 96 - 48, H - 96 - 48);
    const cv::Rect roi(pos.x, pos.y, 48, 48);

    cv::Mat orig = textured_bg(W, H, cv::Scalar(60, 80, 100));
    cv::Mat wm = orig.clone();
    cv::Mat a_soft;
    cv::GaussianBlur(a48, a_soft, cv::Size(0, 0), 0.8);
    add_watermark_alpha_blend(wm, a_soft, pos, 255.0f);
    add_watermark_alpha_blend(wm, a48, pos, 255.0f);

    StillRemoveOutcome r = remove_still(engine, wm, {});
    CAPTURE(r.passes, r.effective_passes, r.rolled_back, r.residual_cleaned);
    REQUIRE(r.outcome == StillOutcome::Removed);
    CHECK(r.passes == 2);
    CHECK(r.residual_cleaned);
    CHECK(patch_mad(orig, wm, roi) < 2.0);
}

TEST_CASE("still-remove detects and removes V1 Large (96px @ 64,64) on ultra-wide 4096x1024 banner",
          "[still-remove][ultrawide]") {
    WatermarkEngine engine;
    const cv::Mat& v1_96 = engine.get_alpha_map(WatermarkSize::Large);
    const int W = 4096, H = 1024;
    const cv::Point pos(W - 64 - 96, H - 64 - 96);
    const cv::Rect roi(pos.x, pos.y, 96, 96);

    cv::Mat orig = textured_bg(W, H, cv::Scalar(70, 95, 75));
    cv::Mat wm = orig.clone();
    add_watermark_alpha_blend(wm, v1_96, pos, 255.0f);

    StillRemoveOutcome r = remove_still(engine, wm, {});
    CAPTURE(r.variant, r.passes, r.effective_passes, r.score);
    REQUIRE(r.outcome == StillOutcome::Removed);
    CHECK(r.variant == "V1");
    REQUIRE(r.bbox.has_value());
    CHECK(r.bbox->x == pos.x);
    CHECK(r.bbox->y == pos.y);
    CHECK(r.bbox->width == 96);
    CHECK(r.passes == 1);
    CHECK(patch_mad(orig, wm, roi) < 1.5);
}
