# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Added

- Nothing yet.

## [1.19.0] - 2026-12-21

### Added

- **Proper macOS `wmr.app` bundle & stapled `.dmg` distribution:** macOS releases now ship as signed, Apple-notarised, and stapled `wmr.app` bundles inside signed, notarised, and stapled disk images (`wmr-macos-arm64.dmg` and `wmr-macos-x86_64.dmg`) with an `Applications` drag shortcut and native `wmr.icns` icon. Both `wmr.app` and the `.dmg` pass `spctl --assess --type execute` (`Notarized Developer ID`) and `xcrun stapler validate`, so macOS Gatekeeper opens `wmr.app` from Finder with no warnings (online or offline).
- **Opt-in macOS CLI symlink management (`wmr install-cli` / `wmr uninstall-cli` & Web UI controls):** Added explicit commands to install, update, or safely remove `/usr/local/bin/wmr` pointing to `wmr.app/Contents/MacOS/wmr`, with guardrails against linking from a mounted DMG or Gatekeeper App Translocation path and against overwriting unrelated binaries. The Web UI now displays a dismissible notice when `wmr.app` is launched outside `/Applications` / `~/Applications` and provides opt-in install/update/remove CLI link buttons in the footer when running from Applications.

### Fixed

- **macOS Gatekeeper rejection on downloaded packages:** Eliminated the unsigned `wmr` bash launcher script on Apple Silicon by configuring `VK_ICD_FILENAMES` / `VK_LAYER_PATH` inside `main()` on macOS (resolving canonical symlink paths cleanly), bundling `MoltenVK_icd.json` and `libvulkan`/`libMoltenVK` under `wmr.app/Contents/Frameworks/` with clean `@rpath` install IDs and `0644` permissions, resolving `migan_512_places2_fp16.mlpackage` from `Contents/Resources/`, and stripping macOS LaunchServices `-psn_*` arguments on Finder launch.

## [1.18.2] - 2026-12-20

### Fixed

- **Windows & Linux SynthID regen crash on CPUs without AVX-512 (issues #6, #7, #8):** Added `WMR_REGEN_PORTABLE` (`ON` by default) to disable `GGML_NATIVE` and compile `ggml-cpu` with a portable AVX2 (`x86-64-v3`: SSE4.2, AVX, AVX2, FMA, F16C, BMI2; no AVX-512) baseline on x86_64 and `armv8.2-a+dotprod+fp16` (Apple M1 baseline) on arm64. Previously, release builds inherited the CI runner's host ISA (`/arch:AVX512` on Windows, `-march=native` on Linux), causing `STATUS_ILLEGAL_INSTRUCTION` (`0xC000001D`) / `SIGILL` during model loading on consumer CPUs without AVX-512. Added a CI guard in `.github/workflows/release.yml` verifying `ggml-cpu` Ninja rules never emit AVX-512 or host-native flags.
- **Windows MSVC source-build compatibility (issue #8):** Defined `NOMINMAX` for MSVC in `CMakeLists.txt` and `tests/CMakeLists.txt` (plus header guards and parenthesized `(std::numeric_limits<unsigned>::max)()` in `src/core/update_check.cpp`) so `<curl/curl.h>` / `<windows.h>` no longer collides with `std::numeric_limits::max()`. Guarded `<unistd.h>` with `#ifdef _WIN32` (`<process.h>` + `_getpid`) in `tests/unit/update_check_test.cpp` so the test target builds cleanly on Windows.
- **Windows console ANSI formatting (issue #7) & stage label:** Enabled `ENABLE_VIRTUAL_TERMINAL_PROCESSING` on Windows console handles in `src/cli/progress.cpp` and `src/core/update_check.cpp` (falling back to plain text if unsupported instead of printing literal `^[[1m` codes), and removed the misleading `"one-time first run"` subtitle from cached sdcpp `Loading model` runs in `src/core/regenerator.cpp`.

## [1.18.1] - 2026-12-20

### Added

- **Web GUI batch ZIP download (`GET /<token>/api/jobs/{id}/download.zip`):** Zero-dependency PKZIP32 STORE-mode archive endpoint (IEEE 802.3 CRC32, UTF-8 filename flag, collision-safe `_clean.<ext>` entry naming) surfaced as a **Download all (N)** button on job cards with 2 or more cleaned files.
- **Web GUI multi-pass & halo cleanup telemetry:** `GuiFile` and `GET /<token>/api/jobs/{id}` now expose `passes`, `effective_passes`, and `residual_cleaned`, displayed in per-file result details when multi-pass removal or post-multipass halo cleanup runs.
- **Web GUI clipboard paste & re-run from removed rows:** Paste images directly from the clipboard (`Cmd+V`/`Ctrl+V`) into the page, and open **Retry…** on already-removed rows (or directly from the Compare dialog) with a per-retry residual cleanup selector.
- **Web GUI zoomable Retry preview & pixel-accurate custom spot placement:** Added a scrollable preview stage with `Fit` / `100%`–`800%` zoom buttons, one-click **Zoom to spot**, **Ctrl/Cmd + scroll wheel** zoom around the cursor, pixelated rendering at ≥300% zoom, a **Custom spot (click image to place)** mode (`36`/`48`/`96 px`, click/drag placement submitting `rect`), editable `X`/`Y` pixel inputs, and Arrow-key 1 px nudging (`Shift+Arrow` = 10 px).
- **Web GUI Compare dialog enhancements:** Added a 2 px vertical split divider with direct pointer-drag scrubbing, high-precision `0–1000` slider bisecting the mark on open and remapping across the visible viewport when zoomed, **Hold to peek Original**, filename header, and a **Retry…** shortcut.
- **Web GUI Quit confirmation dialog & running progress bar:** Replaced native `window.confirm()` with a `<dialog id="quitDialog">`, formatted job card titles consistently in Title Case with outcome summaries, and added a native `<progress>` bar on running jobs.

### Fixed

- **Zoomed Compare dialog layout:** Split `#compare` into a pinned header, scrollable `.cmp-stage` (with stage-pinned `Cleaned`/`Original` chips), and pinned `.cmp-controls` footer so controls never scroll off-screen when zoomed, fixed `#cmpShowBox` sync on zoom, prevented stale-image flash on open, and clipped `#cmpLine` overflow inside `.cmp`.
- **Upload error reporting & offline handling:** Pre-check the 200 MiB per-file limit client-side so one oversized file cannot sink valid siblings in the same batch; surface server JSON `error.message` inline in `#dropMsg` and `#manualErr` (replacing `alert()`); narrow `jfetch()` offline detection to non-JSON 404s; close open dialogs on `showOffline()` and fully disable links for keyboard navigation.
- **Forced-row `bbox` parity:** `JobManager::process_file` now computes the exact erased `bbox` via `get_watermark_config()` on forced rows rather than relying on client-side heuristics.
- **Polling efficiency & UI state races:** Cached terminal job cards to eliminate N+1 polling requests, parallelized active job fetches with `Promise.all`, queued concurrent `refreshJobs()` calls, paused polling while the tab is hidden, and fixed `announceTransitions()` so live status announcements fire reliably.
- **Accessibility & modern web platform compliance:** Added `<dialog closedby="any">` (with Safari `pointerdown`+`pointerup` fallback), `<form method="dialog">` close buttons, modal `overscroll-behavior: contain`, explicit `<label for>` + `aria-describedby="denoiseHint"`, filename-disambiguated `aria-label`s, `aria-hidden="true"` on decorative diamond SVGs, `role="alert"` / `role="list"`, modern `.sr-only` (`clip-path: inset(50%)`), WCAG AA `light-dark()` contrast for muted text/badges, softer `color-mix(in oklab, ...)` borders, and fixed nested drop-zone keyboard activation.

## [1.18.0] - 2026-12-20

### Added

- **Automated multi-pass still-image removal with overshoot rollback and residual halo cleanup** (`remove_still_multipass` in `src/core/still_remove.{hpp,cpp}`): handles stacked/repeated visible watermarks produced by multi-edit workflows (such as Nano Banana 3 feeding a watermarked image back into subsequent edits). After pass 1, wmr measures directional gradient alignment (`g_dot`) and unsigned seam roughness (`g_abs`) along the diamond contour on a local padded ROI, speculatively evaluates subsequent passes using exact float-composed alpha (`1 - (1 - alpha)^k`, avoiding compounded 8-bit rounding error), and automatically rolls back any pass that overshoots or fails to reduce seam roughness. When a positive-to-negative straddle is detected after rollback (common when an underlying mark passed through diffusion/VAE re-encoding and has non-integer effective opacity, e.g. ~2.15x–2.30x), wmr refines the fractional pass strength without over-darkening the interior, then runs a feathered narrow-ring boundary-halo cleanup (`inpaint_diamond_edges` with `feather = true`, `ring_radius = 2`, `residual_thresh = 8`) when residual contour artifacts remain. Single-pass removals remain byte-for-byte untouched.
- **Ultra-wide / ultra-tall banner detection** (`detect_v1_still`): banners where one side exceeds 1024px and the other is <= 1024px (e.g. `4096x1024` Nano Banana 3 exports carrying a 96x96 V1 Large diamond at margin `(64,64)`) are now automatically detected and removed across `wmr remove`, `wmr detect`, batch mode, and the Web GUI. Off-slot high-confidence raw 96px V2 marks (far from V1's `(64,64)` margin) are also accepted by `resolve_still_geometry`.
- **Expanded still-image preset tiers for Nano Banana 3 16:9 / 1440p outputs:** `gemini36-large` now covers short sides `1440–1900` (including `2720x1530` and `2560x1440`) and `gemini36-portrait` covers `800–1050`.

### Fixed

- `WatermarkEngine::detect_watermark` now honors an explicit `force_size` when computing the default watermark position config (previously it always fell back to `get_watermark_config(W, H, variant)`, misplacing forced-Large probes on images with a side <= 1024).

## [1.17.1] - 2026-09-25

### Added

- `--regen-restore-band-sigma`: band-split detail restoration for SynthID
  regen (low band from the regeneration, the entire high band transplanted
  from the original; formulation from the DeSynth / Synthid-Bypass projects,
  reimplemented from scratch - both repos are unlicensed, no code copied).
  Now the DEFAULT restore (sigma 1.95): recovers roughly twice the SSIM of
  the previous Wiener + top-5% restore across the clearance corpus with zero
  observed artifacts (6/6 visual A/B passes), and cleared Google's
  "Verify with SynthID" on bright images from ~1 MP up to 4.3 MP. sigma 0
  keeps the legacy Wiener + top-5% path; lower sigma is always the safer
  direction (larger sigma restores more of the watermarked original). The
  luminance gate is unchanged and mandatory: forcing restoration on dim
  images remains detectable at every tested setting on some images.
- `scripts/build.sh` accepts `EXTRA_CMAKE_ARGS` (e.g. to route around a
  broken CommandLineTools SDK after a macOS update by pointing
  `-DCMAKE_OSX_SYSROOT` at Xcode's SDK).

## [1.17.0] - 2026-09-13

### Added

- Graphical mode: run `wmr` with no arguments (or `wmr gui`) to launch an
  embedded local web UI (127.0.0.1, per-run token, zero external requests).
  Still-image removal with batch drop, per-file results, before/after
  comparison, and downloads. `WMR_BUILD_GUI` (default ON) gates it.
- App icon: a replica of the real calibrated watermark mask in amber on a
  teal tile, dissolving away along the down-right diagonal in a shaped
  S-curve. Browser favicon
  (32/96px PNG + touch icon, token-path routes, no CSP change) and page
  header mark, rendered from the mask by scripts/make_icon.py. A
  cross-platform desktop-app wrapper was investigated and declined.
- GUI polish round: zoom-to-mark and Cleaned/Original captions in the
  compare view; upload-in-flight state with no silent chunk loss; per-file
  batch progress ("file 7 of 100", queue position, "Cancelling...");
  whole-page drop catching with drag highlight and keyboard activation; an
  idle liveness heartbeat that notices a stopped server; stable list
  rendering (no more 500ms full rebuilds); non-default choices surfaced in
  the closed Advanced summary; plain-language cleanup hints and footer;
  hideable finished cards; spoken and tab-title completion signals; and a
  server-side forced-mark size (no client-side image probing).
  The advanced controls are one plain-language question ("Which watermark are
  you removing?" with per-option help and true-scale diamond glyphs) instead
  of the legacy/force/preset trio; each removed file reports the mark's size
  in pixels and how its spot was chosen, with a glance note when no verifying
  search ran; files with no detected watermark get a guided retry that previews the chosen
  diamond at its standard position on the original; the page has a Quit
  button that stops wmr gracefully. The CLI's --legacy/--force/
  --geo-preset help text uses the same vocabulary. The page shows the copyright and a repo link, and surfaces the
  CLI's once-per-24h update check as a notice when a newer release exists.

### Changed

- **`wmr` with no arguments now launches the graphical mode instead of
  printing help.** Set `WMR_NO_GUI=1` (or `CI`) to keep the old behavior;
  `wmr --help` is unchanged.
- Batch mode now exits 1 (was 0) when `--rect` is malformed. The batch still
  stops before processing anything; the exit code now reflects the failure.
- Single-image mode now exits 1 when `--rect` is malformed (was silently
  ignored), including with `--force`; it matches the batch change above.

## [1.16.12] - 2026-09-12

### Added

- **Gemini 3.8 Flash 2K images (about 1700px short side, e.g. 1696x2528 and 1728x2462) are auto-detected and removed.** These carry the LARGE 96px diamond at margin (192,192) - the position the large-size model already predicts - but until now the still search only tried the 36px and 48px templates, and on busy content the confirmation gate failed even at the right position (the poster text under the mark suppresses it). The search now also matches the 96px V2 diamond, and a new calibrated preset `gemini38-2k-portrait` (also usable manually via `--geo-preset`) pins that geometry. A 96px hit is only trusted when it snaps to that preset: the 96px template also matches the legacy pre-3.5 watermark (96px at a 64px margin), which keeps flowing to the legacy path exactly as before (verified byte-identical on the 2400x1792 legacy fixtures). Measured on the reference set: 3 of 6 at 1696x2528 auto-remove; on images where poster content fully buries the mark the fusion and search both stay blind, and `--geo-preset gemini38-2k-portrait` removes at the calibrated position.
- **Auto-detection now also finds marks buried under near-white content (visibility-weighted search).** The Gemini mark is a white overlay, so where it lands on white poster emblems, text, or backgrounds there is literally no signal (a white overlay on white is invisible): on the Gemini 3.8 2K reference set, the plain search scored the true position 0.11-0.41 while the mark was clearly visible on the dark parts of the same footprint. The still-image search gained a second scoring pass that weights each pixel by how much mark its background can show (the "carry", 255 - local background): correlating only against the dark-enough pixels recovered the buried marks at 0.76-0.88, at the exact position. The weighted pass runs only when the plain search finds nothing trusted, and accepts a hit only when it snaps to a calibrated preset AND scores at least 0.60 - the weighting also amplifies content (a watermark-free poster scores up to 0.73 with it), so only a position that matches a measured geometry makes a weighted hit trustworthy. Measured on the reference set: 7 of 8 Gemini 3.8 images now auto-remove (previously 4); the remaining one (a cream-colored poster where even the human-visible part is fragments) needs `--geo-preset gemini38-2k-portrait`. Rejected alternatives are documented in the source: noise-whitening (the noise is structured content, not per-pixel), binary carry masks (degenerate), and bright-excursion capping (no effect).
- `wmr detect` now reports a mark found by the geometry search when the fusion gate cannot confirm it (with the search's NCC score and source), instead of a bare "not detected".

### Changed

- **The 96px V2 diamond mask is rebuilt from real watermarked images** (the Gemini 3.8 reference set), replacing a single old capture. The old mask carried three measurable defects, all now corrected: an alpha noise floor of 0.0083 across the whole 96x96 box (the reverse blend faithfully "un-blended" it from clean pixels, leaving a ~2/255 tone step bounded at the box edge on dark content - vision-verified invisible but instrument-measurable), an over-strong plateau (0.305 vs the measured 0.294-0.296, which now also agrees with the 48px mask's independently calibrated 0.298), and an over-strong feather (up to +0.010). The new mask is a per-pixel robust aggregate (median, outlier rejection against content-leak, ring-based per-image bias correction, deadband) of alpha measurements from 5 real images with confirmed mark positions; low-coverage patches are filled from the old mask's structure rescaled. Leave-one-out validation: it predicts held-out images' measured alpha better than the old mask on every image and every radial bin, removal residuals go from systematically negative (-0.4..-3.3/255) to centered (+-1-2), the box-boundary step is eliminated (measured +5.4 before -> +0.1 after on the mark edge), and the defect was confirmed gone by both pixel-level scans and a strict visual quality gate.
- **The legacy V1 96px mask's noise floor is removed** (0.0077 -> 0.0000), calibrated against a pristine real capture (a Gemini 3.1 Pro image whose mark sits on a pure black background): the mask keeps the old capture's smooth structure with per-ring level corrections from the measurement. Removal on that image went from a -0.9/255 core bias to +0.07 (essentially exact). The V1 36px mask got the same floor subtraction (0.0079 -> 0.0000, tapered so the plateau is untouched; no Gemini 3.5 fixture exists for end-to-end validation, but the floor is definitionally spurious - confirmed noise on both masks that did have validation data).
- **The 48px still mask is confirmed optimal and unchanged**: independent measurements on real 48px-marked images (a black-background capture, a mid-background Gemini 3.8 image, and five textured 2400x1792 paintings) bracket its plateau within measurement noise; its own floor is 0.0008 (negligible). A controlled experiment (the same watermark stamped by the generator on eight pure-color backgrounds spanning gray 0-226, found in the test fixtures) refuted the suspicion that the overlay is not pure white: measured alpha is flat across all background levels, so the pure-white reverse blend is the exact inversion everywhere. That experiment also exposed a measurement pitfall - estimating alpha on bright backgrounds amplifies background error by 10x or more - which is why the 96px plateau was finalized from the low-background measurements (0.2982, independently matching the 48px mask's 0.2983); removal residuals on the reference set are now centered within about +-1.5/255 with no systematic bias.

### Fixed

- **Watermarks that sit on white content are now detected and removed automatically** (validated on Gemini 3.8 Flash images). The Gemini mark is a white overlay, so where it lands on already-white content (poster text, highlights) it leaves no visible change and no signal for the detector: on a real Gemini 3.8 image whose diamond sat across white poster text, the true position scored 0.39 NCC (below the 0.45 bar) and a text artifact won the search instead. The still-image geometry search now suppresses saturated bright content (pixels near white that are strong outliers against their local background) before matching, which lifted that image's true mark to 0.78 NCC and dropped the artifact to 0.20. The suppression cannot erase a real mark: a diamond pixel only exceeds the near-white bar when the background is very bright, and there its deviation from the background is far below the outlier threshold. The Gemini 3.8 mark itself is unchanged from 3.6 (same 48px diamond at the same margin, alpha within measurement noise of the existing mask), so removal uses the existing calibrated alpha and the output is byte-identical to forcing `--geo-preset gemini36-portrait`.
- **Sparkle-shaped poster art is no longer falsely detected and partially erased** (found by batch-processing the full reference corpus: 18 of 111 images had a 36x36 or 48x48 content patch wrongly "un-blended"). Three hardening changes, each backed by measurements: the 36px template is only offered on small outputs (a 36px mark cannot exist on large images - it was matching sparkle art at 0.60-0.73 NCC on clean paintings and regen outputs); an off-table (raw) hit now needs 0.75 instead of 0.60 (above the measured content look-alike range, below every real raw mark; faint real marks at calibrated geometries are covered by the lower snapped bar); and a hit that snaps to a preset is re-scored AT THE PINNED POSITION before being trusted (a content peak can wander inside the 40px snap tolerance from real content - a clean painting's sparkle scored 0.54 raw but 0.055 at the spot it would have been pinned to). Side effect: the watermarked paintings set (48px marks at a 96px margin on 2400x1792) is now removed correctly at the real mark - previously a nearby content hit won the anchored stage and the real mark was left in while the wrong patch was erased. Corpus re-verification after the fix: 77 real-mark removals, 0 false positives, 29 untouched.
- **The V1 (pre-3.5) removal outline is gone.** Visual verification caught a visible watermark outline on all V1 removals, scaling with background darkness (worst on black/blue: +3.3-3.8/255 across the feather, +16.7/255 on the star's tips). Root cause: the V1 mark is an astroid with thin full-brightness arms (alpha 0.4998 along the axes out to r36 where ring-means read only 0.08-0.22, tapering to exactly zero at r48) - no ring-based mask can represent that, and the previous calibration also inherited a background-field estimation bias of about 0.013 alpha. The mask is rebuilt as the per-pixel median of seven pure-color generations (the generator stamped the same mark on each), measured against their exactly known backgrounds - zero estimation error. Residuals after the rebuild: +-0.6/255 rings, +-0.7 tips, zero pixels above 5/255 anywhere. Verified on all 7 calibration colors, held-out yellow, 30 pure-black generations, and both 2400x1792 fixtures.
- **A trusted auto-detected position is no longer vetoed by the confirmation gate when content collides with the mark.** When the geometry search recognizes the mark (snapped to a calibrated preset, or a high-confidence off-table hit) but the downstream fusion score is dragged below its gate by the very content collision described above, removal now proceeds at the searched position instead of doing nothing. The fusion can still veto: a negative spatial correlation at the resolved position means the bright-diamond template anti-correlates there (a dark content shape the polarity-invariant search latched onto), and that case still falls back exactly as before. Explicit `--rect` / `--geo-preset` overrides are unchanged.
- **A hit that snaps to a calibrated preset now removes at the preset's exact position, not the raw search peak.** On busy content the raw peak can sit tens of pixels from the real mark (a poster image drew it 35px off along the correct row); the preset margins are the measured true edges, so a recognized geometry resolves to them (same semantics as the video path). This also makes the documented hard fixture (a faint mark on a busy 896x1200 poster that needed `--geo-preset gemini36-portrait`) resolve automatically.
- **A leak in the new snap-verification closed:** a hit trusted only via the snapped bar whose pinned-position verification fails fell through to the raw return without re-applying the 0.75 raw bar, letting a 0.71 content look-alike near a preset through (poster-dance-summer's sparkle, which survives verbatim in its regen twin). The fall-through now requires the raw bar explicitly.
- Known sub-detection cases, documented: a faint V1 mark on QR-like binary content defeats NCC entirely (spatial 0.13 despite an obvious-to-the-eye mark) - `--force --legacy` removes it at the V1 model position, verified clean; `--legacy --rect` is currently a silent no-op (the rect override only threads into the V2 attempt) - use `--force --legacy` instead until fixed.

## [1.16.11] - 2026-08-27

### Added

- **Offer to reclaim the leftover CPU regen models on CoreML Macs.** If the sdcpp CPU models (`sd_xl_base_1.0.safetensors` + the fp16-fix VAE, about 7.2 GB) are sitting in the cache from an earlier first run while the CoreML (GPU) backend is in use, wmr prints a visible note and offers to delete them (y/N when running in a terminal, default No). They are never needed while CoreML is active and re-download on demand if you ever pass `--regen-backend cpu`. The same cleanup is available any time as `wmr cache --clear-cpu-models`.

### Fixed

- **Model download progress showed a nonsense total and printed a line per tick.** A HuggingFace fetch is a 302 redirect to a CDN, and curl reports the redirect page's own ~1 KB body size as the download total before the real response arrives. wmr latched that first value, so a 6.9 GB download rendered as `6.46 GiB / 1022 B  678855410%`, and the overflowing percent pushed the progress line past the terminal width (wrapping, so every refresh looked like a new line) and past the log-line bucket (one line per tick when piped). The downloader now ignores redirect-phase progress and reports the final response's size, the percent is clamped, the line is capped to the terminal width (the bar shrinks, then the filename truncates), and piped output only prints on milestone changes. The ETA no longer jumps either: the transfer rate is now a 4-second windowed average (tick-level rates swung between 5 and 300 MiB/s on bursty CDN delivery, taking the ETA from 15 seconds to 15 minutes and back within one refresh), and the ETA stays hidden until two full windows of data exist. Resumed downloads also report the absolute size now (the 206 partial-content detection missed HTTP/2 responses, so a resumed fetch showed over 100%).
- **A fresh Mac downloaded the 7.2 GB CPU regen models and then used the slow CPU backend instead of CoreML.** The backend was resolved only after the CPU models were already fetched, and auto picked CoreML only if its models were already cached, so a machine without any models always landed on CPU (several times slower than the CoreML GPU path, after a bigger download). The backend is now resolved first: on a CoreML-capable Mac, auto downloads the CoreML models (about 4.7 GB, with progress, which previously downloaded silently) and uses them, falling back to the CPU backend only if that fails or `--regen-no-download` is set. An explicit `--regen-backend coreml` still fails closed instead of silently switching. The CPU models are fetched only when the CPU path actually runs.

## [1.16.10] - 2026-08-13

### Fixed

- **Automated detection of the Gemini watermark on large images.** Plain `wmr remove` now finds and removes the watermark on large (over 1024px) Gemini 3.6 exports, such as 2400x1792 images. These carry the same 48px diamond as smaller exports, but the old size rule (over 1024px means the older 96px mark) sent detection down the wrong path, so the watermark was missed unless you passed `--force-small`. The position-and-size content search now runs on every image regardless of the size class. Genuine older Gemini 3.5 images that carry the real 96px mark are unchanged: the 48px template does not match them, so they keep using the 96px model with byte-for-byte identical output.

## [1.16.9] - 2026-08-12

### Added

- **New `wmr metadata` subcommand** reports and strips C2PA / AI-provenance metadata from PNG and JPEG images. It is a container-level, lossless-on-pixels strip: it reads raw bytes, drops the C2PA manifest chunk/marker, the AI-specific `tEXt` / `iTXt` keys (ComfyUI, A1111, InvokeAI, Midjourney, Stable Diffusion parameters/prompt/workflow), and APP1 XMP / APP13 IPTC AI markers, and copies the image bytes (PNG IDAT, JPEG entropy) verbatim. It never decodes pixels. Supports `--dry-run` (report only), `--strip-all` (also drop non-AI metadata), and batch directories. This is a distinct concern from the visible diamond removal (reverse alpha-blend) and from SynthID (lossy SDXL regen). See the spec at `docs/research/provenance-metadata-strip-plan.md`.
- **`wmr remove` and `wmr synthid` now strip provenance metadata from the output by default.** Opt out with `--keep-provenance`. Honest note: on today's OpenCV output this strip is a no-op scan. `cv::imwrite` already drops all container metadata on write and injects nothing (a PNG output is exactly `IHDR + IDAT(s) + IEND`; a JPEG output is a default APP0/JFIF plus the entropy tables), so the post-write scan finds nothing to strip and leaves the file untouched. The pass exists so the output stays provenance-free independent of the encoder. The active, load-bearing path is the standalone `wmr metadata`, which losslessly strips input files that do carry metadata.
- **New `--keep-provenance` flag** on `remove`, `synthid`, and `video`. It is the opt-out for the default strip. On `video` it is a documented no-op (the FFmpeg re-encode already writes a fresh container with no carried-over input C2PA boxes).
- **v1 scope: PNG and JPEG.** WebP, AVIF, HEIF, and JPEG-XL are sniffed and reported as unsupported (bytes copied unchanged); MP4/MOV C2PA is not explicitly stripped (the video re-encode already drops it). These are later phases.

## [1.16.8] - 2026-08-09

### Fixes

- **Still-image diamond removal no longer leaves a faint "emboss" outline.** On busy content the position search could land one pixel off the true mark, and because the Gemini diamond is a near step edge (a flat ~0.30 alpha plateau with a ~1px boundary), that single pixel showed up as a light/shadow ridge along the diamond after removal. The snap refinement now suppresses the background with a median filter and re-localizes the mark on the prominence, so it lands on the exact pixel. Removal is back to the exact reverse alpha-blend. Video was unaffected: it already aggregates about 12 frames and runs the edge cleanup.
- **`--rect` (and `--geo-preset`) on `remove` is no longer silently overridden.** An explicit rect forced detection, but the snap refinement then moved the position back to its own guess, so the rect had no effect. Explicit geometry now disables the snap and removes exactly where you said.

## [1.16.7] - 2026-08-09

### SynthID regen (macOS): wmr now manages its CoreML execution cache

- **wmr now auto-manages its CoreML execution cache on macOS so it can no longer balloon.** CoreML's app-scoped compiled-Metal cache (`~/Library/Caches/wmr/com.apple.e5rt.e5bundlecache/`) has no eviction and was observed accumulating to ~138 GB across model re-pins, wmr upgrades, and macOS upgrades (it also produced stale-entry warnings: `The file "manifest.plist" couldn't be opened`, `Unable to load MPSGraphExecutable`). At CoreML init, wmr now clears it when stale (the wmr version, the model pin, or the macOS version changed since the last clear, tracked via a sidecar) or when it exceeds a size threshold (~6 GB, checked with an early-exit walk that stops at the threshold), then lets CoreML recompile (one-time ~30s). Only the app-scoped cache is touched; the shared `~/Library/Caches/CoreML` and the model `.mlpackage` files are never touched. Linux and Windows are unaffected.
- **New `wmr cache --clear-coreml` subcommand** clears the CoreML execution cache on demand and exits (reclaims disk; clears after an event the auto-check might miss).

## [1.16.6] - 2026-08-08

### Breaking

- **Removed the `visible` subcommand.** It was functionally identical to `remove` without `--synthid-attack`: both detect and remove the visible watermark through the same pipeline, and `visible` only differed by not exposing the SynthID option, which is already opt-in on `remove`. Use **`wmr remove`** (the default) instead; it is a drop-in replacement. The visible-removal pipeline itself is unchanged and still covered by `tests/integration/visible_pipeline_test.cpp` (which exercises the engine directly).

### SynthID regen: detail-restoration (higher fidelity, luminance-gated, best-effort)

- **New: optional detail-restoration on the regen output** recovers much of the fidelity SDXL regen loses, without reintroducing a detectable SynthID watermark on the content where it is safe. After regen produces `R`, the top-5%-magnitude pixels of the diff `O - R` are restored onto `R` after a characterized-carrier Wiener filter suppresses the watermark component in the low-mid band. On normal-content images this sharpens faces and foliage out of the uncanny valley (several dB PSNR) and still clears Google's "Verify with SynthID"; on dim images it cannot, so it is gated off there automatically.
- **Automatic by default, luminance-gated.** The tool measures mean luminance: bright images (>= 128) get the restoration; dim images (< 128) get full regen (no restoration). A 10-image clearance study found mean luminance cleanly predicts whether restoration stays clear (10/10, monotone): the SynthID carrier is an additive perturbation whose signal-to-content ratio scales ~1/luminance, so it stays detectable on dim images once the carrier-bearing pixels are restored. Override with `--regen-restore-detail` (force restoration) or `--no-regen-restore-detail` (force full regen, guaranteed removal).
- **Best-effort, not a guarantee.** There is no in-process SynthID verifier, so success cannot be confirmed in-process, and the luminance gate is empirical (10 images; small sample). Detail-restoration *dilutes* the watermark on the restored pixels (below the detector's aggregate threshold); it does not remove it. Use `--no-regen-restore-detail` when you need guaranteed removal.
- See `docs/research/synthid-diff-restoration-analysis.md` for the full investigation, the attenuation dose-response, the 10-image study, and the design.

### Progress UX (perception-grounded feedback for long operations)

- **New progress feedback across regen, video, and batch**, designed around how people perceive waiting: a stage frame (`[1/4]`...`[4/4]`) so you always know what is happening and what is next; per-tile / per-frame progress with count, rate, backend, and an honest ETA (rolling average, hidden until enough samples, never a misleading early guess); one-time costs (first-run model download, first CoreML compile) labeled as one-time so they do not read as stalls; bytes/rate on downloads; and elapsed time + tile count + backend on completion.
- **TTY-aware**: a refreshing progress bar on an interactive terminal; clean append-only milestone lines when piped (CI logs stay linear and greppable). Auto-detected; `--no-progress` suppresses it. Progress writes to stderr, so `wmr ... > /dev/null` still shows it and stdout stays clean.
- Example (regen, terminal): `[3/4] Regenerating  tile 5/12  coreml-gpu  4.1s/tile  0.24 tile/s  ETA 29s`.
- See `docs/research/cli-progress-ux-design.md` for the design (perception principles + the per-operation spec).

### Fixes

- **Fixed a shallow-copy buffer corruption in the multi-tile regen path** (`regenerator.cpp`) that silently overwrote the pre-regen original with the regen output before the detail-restoration pass, making restoration a no-op on images larger than 1024px. Caught by an end-to-end diff against the validated reference (the unit tests missed it, since they used separate buffers). One-line fix (`.clone()`); the shipped restore output is now bit-exact to the validated Python reference.

## [1.16.5] - 2026-08-07

### SynthID regen: bounded the model-fetch download against network stalls

- **Fixed an indefinite hang in the regen model-fetch downloader.** When a re-pinned CoreML UNet (or any regen model) triggered a re-download, `download_pinned_file` (`src/core/model_downloader.cpp`) could block forever if the TLS handshake or the byte transfer stalled: it set no `CURLOPT_CONNECTTIMEOUT` and no `CURLOPT_LOW_SPEED_LIMIT`/`CURLOPT_LOW_SPEED_TIME`, so a stalled CDN connection sat in libcurl's `multi_wait` with no timeout (observed: 24+ min at ~4% CPU before a manual kill, blocked in `poly1305_blocks` TLS decryption). External connectivity was fine (`curl -m 10` to the same URL returned 200), so this was purely the missing per-transfer ceiling. The downloader is the only network call the regen path makes.
- **The fix.** The downloader now sets a 30 s connect/handshake ceiling (`CURLOPT_CONNECTTIMEOUT`) and aborts once the average rate drops under ~1 KB/s for 60 s (`CURLOPT_LOW_SPEED_LIMIT` + `CURLOPT_LOW_SPEED_TIME`), the standard curl stall-detection pair. No absolute `CURLOPT_TIMEOUT` is set, so legitimate slow transfers of the ~5 GB UNet are not killed; even a slow CDN ramp-up stays well above 1 KB/s. Each of the 2 retry attempts is bounded by the same timeouts, and a `spdlog::warn` line now logs the curl rc and HTTP code on each failed attempt. Verified end-to-end against a non-routable blackhole IP (fails at exactly 30 s) and a local connect-then-stall HTTP server (fails at exactly 60 s), both via the real `download_pinned_file` code path. The same downloader is shared by the CPU sdcpp regen path, so cross-platform regen downloads get the same bound.

## [1.16.4] - 2026-08-07

### Update check (notify-only, default ON)

- **Automatic update check.** On a real subcommand, when a human is at a TTY and has not opted out, wmr compares its version to the latest GitHub release tag (fetched once per 24h, cached) and prints a styled three-line notice to stderr when a newer release exists. The notice prints AFTER the command's real output, never to stdout, and never delays or breaks the command.
- **Notify-only and zero-payload.** wmr never downloads a binary or runs fetched code. The single HTTPS GET to `api.github.com/.../releases/latest` sends only a versionless `User-Agent: wmr`, the fixed `Accept` header, and the optional GitHub-issued `If-None-Match` ETag. No version, OS, arch, or id is transmitted. For a visible-only user this is the first network call wmr makes, so it is documented in the README and the notice itself.
- **Opt-out.** `--no-update-check`; `WMR_NO_UPDATE_CHECK=1`; auto-suppressed when stderr is not a TTY, when `CI` is set, or when `DO_NOT_TRACK=1`. `--version`, `--help`, no-args, and parse errors never trigger it.
- **Build.** Behind `WMR_UPDATE_CHECK` (default ON), which links curl (now a base vcpkg dependency) and is fully `#ifdef`-guarded. `WMR_UPDATE_CHECK=OFF` builds with zero update-check symbols and no curl from this feature. An opt-in `[update-check][smoke]` network test is SKIP unless `WMR_NETWORK_TESTS=1`.
- **Internals.** Gate-free `run_update_check` core (CI-testable) plus the gated `maybe_check_for_update` entry hooked at a single chokepoint at the end of `run_cli`. The gzip default of api.github.com requires `CURLOPT_ACCEPT_ENCODING ""` or the body is unreadable. Cache at `~/.cache/wmr/update-check.json`. The cache-path helper `src/core/paths.cpp` (`user_cache_dir()`) was extracted from `regenerator.cpp` so it resolves when regen is OFF.

## [1.16.3] - 2026-08-06

### macOS CoreML regen: ORIGINAL attention + cache/placement fixes

- **macOS CoreML SDXL UNet re-converted with `ORIGINAL` attention**, replacing the `SPLIT_EINSUM` variant shipped since 1.16.0. Honest result: a modest ~1.2x speedup, not the dramatic GPU win originally aimed for. On an M4, a 6-tile 2816x1536 image regenerates in ~183 s with ORIGINAL vs ~223 s with the old SPLIT_EINSUM UNet. The Apple Neural Engine is unused by **both** variants: SDXL's large fp16 attention matmuls are ANE-ineligible, so CoreML routes the UNet to the GPU under `MLComputeUnitsAll`. `SPLIT_EINSUM` did not "collapse to CPU" as previously described; it was GPU-bound too, just slower per forward. Forcing GPU-only (`cpu_gpu`) matched `all` (185 s vs 183 s), confirming ORIGINAL is already GPU-placed. Removal is unchanged: the new UNet cleared 9/9 varied Gemini images (including a double-watermarked img2img generation) against Google's official "Verify with SynthID" verifier at the validated knee (strength 0.10, 50 steps). Full benchmark + the ANE analysis: [`docs/research/coreml-sd-placement.md`](docs/research/coreml-sd-placement.md).
- **New `WMR_COREML_SD_COMPUTE_UNITS` environment variable** (`all` default, `cpu_gpu`, `cpu_ane`, `cpu`) selects the CoreML compute units at runtime, for A/B and as a force-GPU escape. Default is byte-identical to before (unset -> `all`).
- **Fixed the model-cache fast path: re-pinning now reaches already-cached users.** `ensure_coreml_models` returned success when the model files merely existed (no SHA check on the warm path), so a re-pinned UNet or embeds file never reached users who already had the old one cached. The warm path now SHA-verifies against the current pin via an O(1) sidecar marker (`<archive>.sha256.ok`); on a re-pin it removes the old archive and extracted `.mlpackage` **before** downloading the new one, so the cache does not accumulate stale models (peak disk ~= steady state). This fix is what makes both this adoption and any future rollback actually reach cached users.
- **First-UNet-predict timing log** (one line per run) reports placement: hundreds of ms means the GPU path is live, ~10 s means CPU. CoreML exposes no public chosen-unit API, so this is the only runtime placement signal.
- **Existing macOS users re-download the UNet on the first regen after upgrading** (the cache fix detects the SHA change and removes the old one; the cache does not grow). The embeds file is unchanged, so it is not re-downloaded.

## [1.16.2] - 2026-08-05

### SynthID regen is now cross-platform (CPU on Linux/Windows/macOS Intel)

- **`--synthid-attack regen` now builds and runs on Linux, Windows, and macOS Intel** (it was macOS-Apple-Silicon-only in 1.15.0-1.16.1). Two new CMake pieces fix the build gaps that forced it off those platforms in v1.15.0:
  - `WMR_REGEN_CPU_ONLY` forces the stable-diffusion.cpp GPU backends off (CUDA/Vulkan/Metal/OpenCL) for the GPU-less CI/release legs. It also forces the underlying `GGML_*` defaults off, because ggml turns `GGML_METAL` on by itself on Apple regardless of `SD_METAL`, so disabling `SD_METAL` alone was not enough.
  - A macOS cross-arch guard sets `GGML_NATIVE=OFF` when the target architecture is not the host, so ggml's host-cpu probe stops emitting `-mcpu=apple-m1` (which the x86_64 cross-compile target rejects).
  macOS Apple Silicon keeps its Metal backend (unchanged). The Linux/Windows/macOS Intel release binaries ship CPU-only regen (slow but correct); a GPU backend for faster regen there is a follow-up.
- **Aligned the CPU regen sampler with the validated CoreML config.** The CPU path now uses deterministic Euler (`EULER_SAMPLE_METHOD` + the SDXL discrete schedule), matching the `CoreMLSDEulerScheduler` the strength-0.10 removal knee was validated against. It previously used Euler-ancestral (`EULER_A`), which re-injects noise each step and over-denoises at the same 0.10 strength (more lossy, not a lower removal threshold). The step math is identical on both paths (`int(N*strength)` = 5 steps at 0.10/50); lowering the CPU strength to 0.05 instead would collapse to 2 steps and under-remove. The validated 0.10 @ 50 now applies uniformly across backends.
- **CPU-path model downloads moved to the project's own HuggingFace repo** (`froggeric/wmr`; was `stabilityai` + `madebyollin`). The SHA256 pins are the content-addressed LFS oids, unchanged by the mirror. The two mirrored files (`sd_xl_base_1.0.safetensors`, ~6.5 GB; `sdxl_vae.safetensors`, ~335 MB) must be present on `froggeric/wmr` before the tagged release.
- **Build/CI.** `WMR_BUILD_REGEN=ON` re-enabled on the linux/windows/mac-x86_64/tests CI legs with `WMR_REGEN_CPU_ONLY=ON`; mac arm64 unchanged.

## [1.16.1] - 2026-08-05

### SynthID regen: validated removal knee + lighter/faster defaults

- **`--regen-steps` default 20 -> 50.** Now exactly matches the configuration validated against Google's official "Verify with SynthID" detector. Removal is governed by `--regen-strength` (the schedule's starting noise level), not by the step count (N = denoise granularity); N=20 and N=50 at strength 0.10 are removal-equivalent, and N=50 is the tested config (a small fidelity bonus at an acceptable speed cost).
- **Validated removal knee.** Strength 0.10 @ N=50 (5 denoise steps) cleared 9/9 varied Gemini images over two rounds of Google's detector, including an image-to-image generation that carries SynthID twice. Lighter strengths are not reliably safe: 0.08 (4 steps) clears singly-watermarked images but misses the double-watermark case; a pure VAE round-trip (0 diffusion) clears only ~40%. Default stays 0.10. PSNR versus the input is ~29-41 dB, content-dependent (corrects an earlier optimistic "38-45 dB" claim in the README + `--synthid-attack` help). Full knee map + the VAE/upscaler study: [`docs/research/synthid-light-reconstruction-attacks.md`](docs/research/synthid-light-reconstruction-attacks.md).
- **`scripts/build.sh` builds FULL by default.** Drops the "lean" default: AI denoise + MI-GAN are on everywhere, SynthID regen + CoreML SD are on by default on macOS (off on linux/windows/mac-Intel due to sdcpp build gaps). Set `WMR_AI_DENOISE=0` / `WMR_AI_MIGAN=0` / `WMR_BUILD_REGEN=0` to opt a feature out. The CMake `WMR_BUILD_*` options + `#ifdef` guards remain (platform/CI gating).
- **Fixed `scripts/build.sh` `COREML_SD=1` configure failure.** The `WMR_BUILD_AI_COREML_SD=1` path emitted a malformed `-DCMAKE_OBJCXX_COMPILE_OBJECT=...` that CMake rejected (`Unknown argument -c`), silently leaving a regen-free binary. The 1.16.0 OBJCXX fix (enable OBJCXX once, `if(APPLE)`) makes that override unnecessary; it is dropped.

## [1.16.0] - 2026-08-05

### Removed: spectral SynthID detection + suppression (did not work)

- **BREAKING: the spectral SynthID detection and suppression path is removed.** The spectral detector (`SynthidDetector`), the codebook and codebook-free subtractors (`CodebookSubtractor`, `NoiseResidualSubtractor`), the codebook builder (`CodebookBuilder`), the spectral codebook format, and `FftContext` are deleted, along with the `src/synthid/` directory and the FFTW3 dependency. The `build-codebook` subcommand is gone.
- **Why.** The spectral detector scored **ROC AUC 0.20** on 8 Google-official-verifier-labeled images (worse than random; its score was a content-property constant with no discrimination). A deep study (14 sources, 16 adversarially verified claims) found no reliable third-party SynthID-Image detection exists. A clean codebook is inert on content images (carrier ~0.025/255 is below the noise floor; +0.16 to +0.38% attenuation over baseline, within noise). Keeping the path meant shipping a detection + suppression capability that provably did not work. Full evidence and the conditions to revisit detection: [`docs/research/synthid-spectral-removal-record.md`](docs/research/synthid-spectral-removal-record.md).
- **SynthID is now regen-only.** The only SynthID operation is `--synthid-attack regen` (lossy SDXL img2img, the single attack the published literature reports as validated). `--synthid-attack` is kept as a pluggable method selector (IsMember set `{"regen"}`, default `regen`) so a future SynthID method is a localized add. On `remove`, regen runs only when `--synthid-attack` is explicitly passed (it is lossy and downloads ~6.5 GB, so opt-in). On `synthid`, regen runs by default.
- **`wmr detect` is visible-only.** SynthID detection is gone: the only verifier is Google's manual in-app "Verify with SynthID" tool (not an API wmr can drive), and the detector we had showed no discriminative power.
- **Removed CLI flags:** `--codebook`, `--codebook-free`, `--phase-adaptive`, `--lab-a`, `--no-content-guard`, `--synthid-strength`, `--carrier-grid`, and `--synthid` (on `remove`).
- **Removed tests:** `spectral_codebook_test`, `codebook_subtractor_test`, `codebook_builder_test`, `fft_context_test`, `synthid_wording_test` (the spectral honesty-lock, obsolete once spectral is gone), `lab_a_experiment_test`. `synthid_attack_cli_test` is reworked for the `{regen}`-only contract.
- **Build changes:** FFTW3 dropped from `CMakeLists.txt`, `tests/CMakeLists.txt`, `vcpkg.json`, `scripts/build.sh`, `CMakePresets.json`. The default build is FFT-free (FFTW3 was spectral-only). The regen path (`regenerator`, `coreml_sd_*`, `external/stable-diffusion.cpp`) is unchanged.
- **Documentation.** README rewritten for the regen-only SynthID contract (no detection; `--synthid-attack {regen}`, default `regen`) and audited against the actual CLI (fixed the stale `--denoise` default to `off`, version labels). Two research docs added: `synthid-detection-validation.md` (our spectral detector vs 8 Google-labeled images: ROC AUC 0.20) and `synthid-detection-feasibility.md` (a 14-source deep study of third-party SynthID detection, 16 adversarially verified claims). Canonical decision record: `synthid-spectral-removal-record.md` (what was removed, why, what was tried, the data blocker, conditions to revisit). `wmr detect` is documented as visible-only. 13 prior research docs preserved as the findings record.

## [1.15.0] - 2026-08-04

### SynthID diffusion-regen mode (the only validated SynthID scrub)

- **feat: native SynthID diffusion-regen mode (`--synthid-attack regen`, SDXL img2img via stable-diffusion.cpp, tiled 4K, behind `WMR_BUILD_REGEN`).** A new `--synthid-attack {off|spectral|regen}` flag selects the SynthID invisible-watermark attack. The default stays `spectral` (the frequency-domain heuristic suppressor, unchanged). `regen` runs a low-strength SDXL img2img regeneration of the whole image through a vendored [leejet/stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp) (pinned at commit `50062a4b`) and its `ggml` backend (commit `eced84c8`). This is the only attack the published literature reports as validated against SynthID-Image.
- **Tradeoffs, stated plainly.** It is lossy (typical output 38 to 45 dB PSNR versus the input). It downloads ~6.5 GB (SDXL base checkpoint) + ~335 MB (fp16-fix VAE) on first use, SHA256-pinned to the HuggingFace LFS content oids and cached in `~/.cache/wmr/`; the model and VAE are NOT bundled. It leaves a detectable diffusion-output footprint (it is an attack on the watermark, not invisibility). Google's official "Verify with SynthID" verifier is manual-only (no API; ~10 checks/day), so success cannot be confirmed in-process. It does NOT remove the visible Gemini diamond at strength 0.10; run `wmr remove --synthid --synthid-attack regen` (visible reverse-blend first, then regen) for both.
- **Tiled img2img preserves up to 4K.** Tiles overlap and cosine-feather so seams are not visible; `--regen-no-tile` forces whole-image (fails above ~1024px on most GPUs). Knobs: `--regen-strength` (0.02 to 0.15, default 0.10), `--regen-steps` (default 20), `--regen-no-download`, `--regen-model-path` / `--regen-vae-path`.
- **Build wiring.** `vcpkg.json` gains an opt-in `regen` feature (deps `curl` + `openssl`); the default manifest stays regen-free and curl-free. `scripts/build.sh` inits the `external/stable-diffusion.cpp` submodule when `WMR_BUILD_REGEN=1` (mirroring the NCNN pattern). The release matrix builds all 4 legs with `WMR_BUILD_REGEN=ON`; the `tests` job runs the pure-unit `[regen]` tests (the model smoke SKIPs on the runner, no model cached).
- **Honesty lock.** The `--synthid-attack` help text and the README call this "validated" only in the published-measurement sense and state every caveat; the existing wording test (`tests/unit/synthid_wording_test.cpp`) still passes.

### CoreML SDXL regen backend (mac, faster than CPU)

- **feat: CoreML SDXL img2img backend (`--regen-backend coreml`, behind `WMR_BUILD_AI_COREML_SD` + `WMR_BUILD_REGEN`).** A native CoreML implementation of the SDXL img2img pipeline, ported from `apple/ml-stable-diffusion` tag 1.1.1, replaces the broken Metal/Vulkan mac path. The UNet and VAE encoder/decoder are compiled `.mlpackage` models loaded at runtime via the CoreML framework; the two text encoders run once at dev time to precompute the empty-prompt embeddings, which are baked into a small `.bin` and loaded at runtime (the text encoders are not shipped). On M4 (16 GB), an 896x1200 image (~2 tiles) regenerates in ~18 seconds, ~3.4x faster than the CPU backend's ~231s in total wall time (inference-only the speedup is ~13x; the one-time model load below dominates single-image wall time). One-time model load is ~50 seconds. Expected 4K tiled performance: ~3 minutes total.
- **mac `auto` backend now prefers CoreML.** When `--regen-backend auto` (default) and the CoreML models are present at `$WMR_COREML_SD_MODELS_DIR` (defaults to `~/.cache/wmr/coreml-sdxl/`), the regen path uses CoreML on Apple Silicon. Falls back to CPU if models are missing or load fails. The broken Metal/Vulkan path is no longer attempted on mac.
- **Platform scope in v1.15.0.** The regen backend ships in the macOS Apple Silicon release binary only (CoreML SD, plus the sdcpp CPU backend there). The Linux, Windows, and macOS Intel release builds do not include sdcpp this cycle: it needs Vulkan/glslc on the linux CI runner and MSVC validation on Windows (release-engineering that was never CI-tested when Phase 2 regen landed). On those platforms `--synthid-attack regen` falls back to the spectral suppressor. Cross-platform CPU regen returns in a later release.
- **Models auto-download from HuggingFace.** The CoreML runtime models (~4.5 GB: UNet + VAE encoder/decoder + the baked empty-prompt embeds `.bin`; the text encoders are not shipped) download on first use from `huggingface.co/froggeric/wmr` (SHA256-pinned, cached in `~/.cache/wmr/coreml-sdxl/`); `--regen-no-download` refuses. Manual conversion (with `--custom-vae-version madebyollin/sdxl-vae-fp16-fix`, mandatory because the base VAE darkens in fp16) remains a fallback; see the README.
- **Honesty reiterated.** This is still a lossy img2img regen. The CoreML and CPU backends produce similar outputs (inter-backend mean diff ~1.23/255). Success is verifiable only via Google's manual "Verify with SynthID" tool (no public API). Performance may improve with future GPU/ANE placement work (the UNet likely runs on CPU today).
- **License: apple/ml-stable-diffusion (MIT).** The converter and SDXL model are under the MIT-licensed `apple/ml-stable-diffusion` repository, with the SDXL model itself under CreativeML Open RAIL++-M (already noted for the sdcpp model in `LICENSE-THIRD-PARTY.md`).

### SynthID codebook builder correctness (dots artifact + OOM guard)

- **Discriminative carrier selection in `CodebookBuilder`.** The carrier gate `consistency_bgr` was `1 - std/max_std`, which saturated at ~0.999 across ~100% of FFT bins on near-identical captures (the per-bin magnitude std was tiny relative to the global max). The subtractor then fed the stored averaged magnitude (the visible diamond's broadband FFT) into ~97% of bins and imprinted the "dots" artifact. Replaced the magnitude-variance metric with the reference method's discriminative score `normalize(log1p(mean_magnitude) * phase_coherence)`, where phase_coherence is the cross-capture mean resultant length. The magnitude factor floors zero-magnitude background bins (pure-black captures); the phase-coherence factor drops content bins. Active-bin fraction on `gemini_black` drops from 100% to 1.1% (the diamond footprint); on content it is 0% (carrier not resolvable above the noise floor). WMRCB02 format unchanged; v1 codebooks stay compatible. Only affects codebooks rebuilt via `build-codebook`; the default codebook-free path is untouched.
- **Degenerate-codebook OOM guard.** `CodebookSubtractor::remove_synthid` now rejects a profile whose magnitude plane is all-zero / non-finite or whose consistency is NaN (the 0/0 from byte-identical captures). Previously the NaN/zero cascade through `polarToCart` to FFT could trigger a multi-exabyte allocation (crash). Now it logs a warning and skips the codebook subtraction; the phase-noise disruption still runs.
- **`--no-content-guard` evaluation flag.** Opt-in flag on `synthid` / `remove` that bypasses the content-image guard (`is_content_image -> num_passes=0`) so a codebook acts on content for attenuation measurement. Not a default; the guard stays on for normal use.
- **Evaluation.** `docs/research/synthid-clean-codebook-eval.md` measures the clean codebook on real content: on `gemini_random` / 896x1200 content the codebook is effectively inert (+0.16 to +0.38% band attenuation over the phase-noise baseline, PSNR 33 to 45 dB) because the carrier is not resolvable above the content noise floor. The contaminated codebook imprints the visible diamond (bright concentration in the corner) plus a scattered dot field; the clean codebook does neither. The clean codebook is not shipped as a default.

### SynthID Phase 0: honesty reframe + codebook correctness + verification

- **SynthID claims softened to "suppress".** The spectral path cannot verifiably remove the invisible SynthID-Image watermark: it is a content-conditional neural watermark (arXiv:2510.09263) and Google exposes no verifier API (only the manual in-app "Verify with SynthID" tool). Every user-facing string that refers to this path now says "suppress"/"heuristic" rather than "remove": the CLI banner, the `synthid` subcommand and flag descriptions, the per-step `spdlog` lines (codebook and codebook-free paths), and the README. The VISIBLE Gemini/Veo diamond path genuinely removes (exact reverse-alpha-blend), so its "remove" wording is unchanged. A source-level Catch2 test (`tests/unit/synthid_wording_test.cpp`) locks the wording against regressions.
- **Codebook phase-averaging fix + phase-consistency gate (WS2a).** `CodebookBuilder::finalize` averaged FFT phase arithmetically, which is wrong for a circular quantity: `cv::phase` reports negative-true-phase bins as greater than pi, so the old mean corrupted every negative-phase bin. It now accumulates cos/sin and takes the mean via atan2, and stores a phase-consistency plane (mean resultant length, 0 to 1) that soft-gates the subtractor so incoherent bins are attenuated. The `.wcb` format bumps to `WMRCB02`; v1 (`WMRCB01`) codebooks stay compatible (the new plane defaults to all-ones, a no-op).
- **R/B channel-weight verification + WS2a gate regression probe (WS1b).** Added `tests/unit/codebook_subtractor_test.cpp`: a fixture-backed R/B carrier-energy ordering probe that asserts B > R on the multi-color pure-color Gemini fixtures (confirming the `{0.85, 1.0, 0.70}` BGR weights' load-bearing sub-claim; a strict G > B > R is not cross-fixture invariant across capture types, so the weights stand unchanged), plus a synthetic WS2a phase-consistency gate regression probe. A fixture-backed A/B residual comparison is vacuous on uniform captures (magnitude-variability and phase-incoherence are coupled there), so the synthetic test forces the high-consistency/low-phase-consistency case the gate exists for and proves it attenuates exactly that bin.
- **Carrier-bin seeding helpers + (48,96) leakage gate (WS2b).** Added `seed_carrier_bins`, `SpectralCodebook::merge_from`, and `find_exact_profile`, plus an opt-in `--carrier-grid "x,y;..."` flag on `build-codebook` that opens the subtractor's gate at named FFT bins. Seeding sets BOTH the `consistency_bgr` and `phase_consistency_bgr` planes, since the WS2a gate would otherwise silently no-op a single-plane seed; `merge_from` combines activation and magnitude but preserves the left codebook's phase. The (48,96) bin grid from a published reverse-SynthID repo could not be confirmed as a real invisible carrier (`docs/research/synthid-48-96-leakage-check.md`: the canonical near-uniform fixture's off-grid control also collapses, so the leakage signal is non-discriminative; the arithmetic coincidence with the visible diamond's 48/96 px sizes remains suspicious). Verdict INCONCLUSIVE_LEAKAGE_SUSPECTED, so the helpers ship INERT: no default grid for any resolution, and absent the flag the output is byte-identical to 1.14.2.
- **Codebook consistency-metric DC fix (Phase 0.5).** `CodebookBuilder::finalize` computed `consistency_bgr = 1 - std/max_std` with the max std taken globally via a bare `cv::minMaxLoc`, and DC (per-image mean brightness) always dominated it, saturating the magnitude-variability gate near 1.0 across the whole spectrum. The gate was effectively a no-op, so only the WS2a phase-consistency gate was doing any discriminating. The max-std normalization now excludes the DC neighborhood (radius-4 around DC and its 3 wraparound grid corners), so the magnitude gate separates stable carrier bins from variable content again. A re-measurement on SynthID-positive / visible-mark-negative fixtures (`docs/research/synthid-content-fixture-analysis.md`) confirmed the (48,96) grid is still not a resolvable carrier (WS2b stays inert by default) and the per-channel split is consistent with the existing weights, which are unchanged. Only affects codebooks rebuilt via `build-codebook`; the default codebook-free path is untouched.

## [1.14.2] - 2026-07-24

### Gemini 3.6 48px watermark: cleaner still + video removal

- **Averaged still alpha.** `v2_diamond_48_still` is now the average of 10 distinct Gemini 3.6
  generations (each with the mark on a near-uniform-black patch), not a single capture,
  suppressing per-pixel capture noise ~3x. Still removal stays exact (the SynthID carrier in
  the mark region is only ~0.025/255 and content-correlated, so averaging buys a real but
  small shot-noise reduction).
- **Video uses the still alpha.** The 48px Gemini video mark is now removed with this same
  clean still alpha instead of the video-path 48px capture, which was slightly
  under-calibrated (non-black capture background + approximate correction). The still alpha
  is the single clean source for both still and video 48px removal.
- **Video diamond edge cleanup (default-on).** After the reverse-blend, the Gemini/Veo video
  path repairs the faint border/halo at the diamond's edge with `inpaint_diamond_edges` (the
  validated "U4" recipe: a TELEA inpaint confined to a thin boundary ring, residual-gated so a
  clean reversal is untouched). It only touches the edge ring; the recovered interior and the
  untouched exterior stay byte-for-byte intact. `--no-edge-cleanup` disables it for a pure
  reverse-blend. It is a safe no-op when the mark sits on a clean background (fires only when
  there is a real edge residual, e.g. busy/compressed footage).
- **Watermark masks exported + legacy 48px video alpha removed.** The alpha masks are now in
  `assets/watermark-masks/` as standalone PNGs (with a README) for community reuse. The 48px
  detection template uses the same clean still alpha as removal, and the mis-calibrated legacy
  `v2_diamond_48` video capture (~5% wrong shape, peak 0.34) has been removed entirely (no
  fallback to it anywhere). NCC is magnitude-invariant, so detection is unaffected (still ~1.0);
  this is a consistency + dead-code cleanup.
- **Gemini 3.6 video watermark magnitude corrected.** A pristine measurement across 3 clean
  1280x720 videos (360 frames, mark on a uniform dark patch) puts the video alpha at peak
  0.304 / center 0.301, the same as the still alpha, not "stronger" as an earlier busy-fixture
  reading suggested. So the still alpha (used for video since the averaged-alpha change) is the
  correct magnitude for both. 1280x720 auto-detects cleanly (margin 96,96, 48px, score 1.00).

## [1.14.1] - 2026-07-23

### Still-image watermark auto-geometry + exact removal

First tool to auto-detect and exactly remove Gemini 3.6 Flash's visible watermark.
Supersedes the intermediate 1.13.0 / 1.14.0 releases (yanked). Cumulative change since
1.12.0:

- **Auto-detect the watermark position and size.** A polarity-invariant NCC template
  match, anchored on the predicted position then widened to the bottom-right corner,
  finds the mark and its size (36px Gemini 3.5, 48px Gemini 3.6, 96px large) with no
  manual geometry: `wmr remove` just works. `--rect`/`--geo-preset` force a position for
  faint marks; `--no-auto-geometry` opts out.
- **Exact reverse-alpha-blend by default.** `original = (watermarked − α·logo)/(1−α)`,
  the mathematical inversion, with no blur. The old Gaussian "cleanup" was inpainting
  that left a "blurred translucent area"; it is now opt-in (`--denoise`) and
  **residual-only** (it predicts clean content with cv::inpaint and blends it in only
  where the reversal left a real residual, never blurring a clean removal).
- **Dedicated Gemini 3.6 still alpha.** The 3.6 small diamond is 48px and rendered
  weaker (~0.31) than the 48px video diamond (~0.40); a capture from a real 3.6 image
  (at the mark's true top-left, no median, on a pure-black patch so decontamination
  yields the true alpha) gives an exact reversal. Templates are native per size and
  never resized (intensity is source-dependent; resizing smears the edges).
- New still flags on `remove`/`visible`/`detect`: `--rect`, `--geo-preset`,
  `--no-auto-geometry`; `--denoise {off|soft|ns|telea}` (+`ai` on AI builds), default
  `off`.

## [1.14.0] - 2026-07-23

### Changed: visible removal defaults to the exact reverse-blend (no blur)

The visible-watermark removal is now a pure reverse-alpha-blend by default, the
mathematically exact inversion. Previously a Gaussian "residual cleanup" ran after
it by default, which was inpainting (a blur-fill of the region with its surroundings)
and left a visible "blurred translucent area," especially on textured backgrounds.
Measured on a textured test image: the cleaned patch now matches the surrounding
texture (std 62.9 vs band 64.5) with zero change outside the watermark box.

- `--denoise` is now always available (not just AI builds); default is `off`.
- The opt-in cleanup (`--denoise ns|telea`, or `ai` on AI builds) is **residual-only**:
  it predicts the clean content with cv::inpaint and blends it in ONLY where the
  reverse-blend left a real residual, so a clean removal is left byte-for-byte intact
  (no whole-region blur).

### Added: dedicated Gemini 3.6 still alpha (exact reversal)

The 3.6 small diamond is removed with a dedicated 48px still alpha captured from a
real 3.6 image, instead of the 48px *video* alpha (which is stronger and over-removed
stills). On a uniform-black test image the new alpha reverses the mark near-exactly
(residual-diamond correlation 0.10 vs 0.33 with the video alpha; detection spatial
NCC 1.000). The engine applies its existing background decontamination, so the
captured alpha yields the watermark's true alpha.

## [1.13.1] - 2026-07-23

### Fixed: Gemini 3.6 small watermark is 48px, not 36px

1.13.0 shipped the still auto-geometry search but removed with the wrong mask:
Gemini 3.6 Flash's small diamond is **48px** (the same asset the video path uses for
small watermarks), not the 36px Gemini 3.5 still alpha. On a uniform background the
36px alpha under-covered the 48px mark, leaving a faint diamond ghost. Measured on
`test4`: the 48px alpha matches the mark at NCC 0.997 (vs 0.685 for 36px) and the
reverse-blend residual drops ~74%; after the fix the cleaned patch is statistically
identical to the surrounding background.

- The search now tries **both** 36px (Gemini 3.5) and 48px (Gemini 3.6) diamond
  templates and uses whichever fits, so removal runs with the matched-size alpha.
- A manual override (`--rect` / `--geo-preset`) also uses the correct size: a 48px box
  or the `gemini36-portrait` preset drives the 48px alpha (the previous default-36px
  was the bug for forced removal too).
- The calibrated preset `gemini36-portrait` is now 48px @ margin (94,96) for 896x1200.

### Fixed: `--geo-preset` now lists and validates the presets

`--geo-preset` uses an IsMember validator, so the help text shows the valid names
(`gemini36-portrait`) and an unknown name is rejected with the list, instead of being
silently ignored. `detect` reports the matched region size (e.g. 48x48), so the
resolved geometry is visible, not just the V1/V2 profile.

## [1.13.0] - 2026-07-23

### Still images: automatic watermark geometry (Gemini 3.6 Flash)

Gemini 3.6 Flash places its small 36px diamond watermark bottom-right as before,
but at a margin the position model no longer predicts. For an 896x1200 image the
model predicts margin 84; the real Gemini 3.6 margin is ~100. The ~16px gap exceeds
the old ±3px refinement, so even a clearly visible mark was reported "not detected"
(a positional bug, not a faintness one). Still images now content-detect the
position like the video path (shipped 1.12.0), adapted for the single-image reality.

- The search is **anchored** on the model-predicted position first (±40px, where the
  model is usually within ~20px), then **widened** to the bottom-right corner if the
  anchored hit is not trusted. A blind full-corner scan is unsafe on a single busy
  still (no temporal consistency to separate a faint mark from corner content).
- Regression guard: a snapped (on-table) hit is trusted at the 0.45 floor; a raw
  off-table hit must clear 0.60 before it overrides the model. V1 and V2-large keep
  today's exact model (the search runs only for V2 small).
- New flags on `remove` / `visible` / `detect`: `--rect x,y,w,h` (manual override),
  `--geo-preset <name>` (named geometry), `--no-auto-geometry` (use the model). An
  explicit `--rect`/`--geo-preset` forces removal at that position even when the
  detector's confidence is too low to confirm a faint mark. Precedence:
  `--rect` > `--geo-preset` > auto-detect > model.
- First calibrated preset: `gemini36-portrait` (896x1200, margin 100). The table
  grows as more resolutions are measured; the model stays the fallback.
- Pure OpenCV logic in a new `still_geometry` unit, unit-tested without FFmpeg.
- Note: the geometry search is polarity-invariant but the downstream NCC fusion is
  max-only, so a dark-on-bright mark it localizes can still be rejected; use
  `--rect`/`--geo-preset` then.

## [1.12.0] - 2026-07-14

### Video: automatic watermark geometry detection

The Gemini/Veo video path now detects the watermark's corner position and logo
size from the video content, so `--variant` is no longer required. The search
samples frames, runs a polarity-invariant template match against the real alpha
assets (48/96 px diamond, 68x30/99x43 Veo text) in the bottom-right corner, then
snaps the result to the known geometry table. `Auto` (the default) uses this
search and falls back to the resolution-based guess.

- `--variant {720p-1|720p-2|1080p}` still forces a geometry and disables the
  search; `--no-auto-geometry` opts out and uses the resolution guess.
- `--rect x,y,w,h` is now available on the standard Gemini/Veo path too (it was
  NotebookLM-only). Precedence: `--rect` > auto-detect > `--variant` > resolution.
- A regression guard keeps a video that already works unchanged: a snapped
  (on-table) detection is trusted, but a raw off-table detection must score at
  least 0.60 before it overrides the resolution guess.
- Detection is pure OpenCV logic in a new `geometry_detector` unit, unit-tested
  without FFmpeg (it recovers 720p-1, 720p-2 via position snap, 1080p, and is
  polarity-invariant).

## [1.11.0] - 2026-07-14

### macOS: Developer ID signing + notarization

The macOS arm64 and x86_64 packages are now **Developer ID signed + notarized**.
Gatekeeper allows them on first launch (a one-time online check) with no
`xattr -dr com.apple.quarantine` step. Distribution format changed `.tar.gz` to
`.zip` (tar.gz discards the notarization ticket's extended attributes). Run
commands in the README download table updated accordingly.

- CI imports a "Developer ID Application" cert from a GitHub secret, signs every
  dylib (libvulkan, MoltenVK) and the Mach-O executables with hardened runtime,
  then submits the zip to Apple's notary service via an App Store Connect API key.
- Signing is gated on the `MACOS_CERTIFICATE` secret: if absent, the build ships
  the old ad-hoc/unsigned artifacts in a `.zip` (never crashes the release).
- Linux and Windows are unchanged.

## [1.10.1] - 2026-07-13

### NotebookLM: MI-GAN-everywhere on Apple Silicon + `--notebooklm-method` toggle

On Apple Silicon (native arm64), MI-GAN now runs on **every** NotebookLM scene by
default: the complexity gate (NS for uniform scenes) is skipped, since CoreML on
the Neural Engine makes MI-GAN fast enough (~28 ms/frame) that the NS speed
optimization is moot there. A/B-verified (26 uniform frames, MI-GAN-vs-NS mark-ROI
delta 0.49/255 ≪ 3.0/255; no hallucinated texture on flat backgrounds). The
pipeline is encode-bound (x264 slow/CRF 14), so MI-GAN-everywhere costs only ~+20 s
on a 5-min video.

- **`--notebooklm-method {auto|ns|migan}`** (re-adds the flag 1.9.0 removed, now as
  an *override*): `auto` = the platform default (MI-GAN-everywhere on Apple Silicon,
  complexity-gated elsewhere); `ns`/`migan` force one. NS remains the fallback when
  MI-GAN is unavailable (not built, or model failed to load).
- **Unchanged elsewhere**: Apple Intel (x86_64, no Neural Engine, incl. a Rosetta-
  translated arm64 binary) + Linux/Windows (ORT, ~225 ms/frame) keep the complexity
  gate (NS for uniform, MI-GAN for intricate).
- **Behavior change** (Apple Silicon only): `--notebooklm` default shifts from
  NS+MI-GAN mix → MI-GAN-everywhere. Use `--notebooklm-method ns` to restore the
  old per-scene NS-on-uniform behavior.
- The complexity-analysis pass (a full sequential decode + Sobel per scene) is now
  skipped when it won't be consulted (forced `ns`/`migan`, or `auto` on Apple
  Silicon), a minor speedup.
- Routing lives in the pure, arch-agnostic `resolve_inpaint_method(complexity,
  threshold, has_migan, requested, platform_default)` (the arch decision is in the
  caller, so `notebooklm_gates_test` stays arch-independent).

## [1.10.0] - 2026-07-13

### NotebookLM: native CoreML MI-GAN on macOS (~11× faster)

On macOS, the MI-GAN inpainter now runs as a **native CoreML fp16 model on the
Neural Engine** — **~28 ms/frame** (vs ~225 ms on ORT-CPU; ~11× faster), A/B-
verified to match the ORT baseline within Δ1.9/255 on 12 NotebookLM scenes. This
**replaces ONNX Runtime entirely on macOS** (CoreML is a system framework — no
vendored lib; the 27 MB `.onnx` + ORT dylib are dropped from the mac packages,
replaced by a 14 MB `.mlpackage`). The same `.mlpackage` is arch-neutral, so
**Intel Macs now get MI-GAN too** (1.9.0 left them MI-GAN-free). Linux/Windows are
unchanged (ORT-CPU).

- **Why not the 1.9.0 CoreML path:** that finding ("CoreML is slower, 602 ms") was
  ONNX Runtime's *CoreML execution provider* — its graph-partitioning overhead
  (only 375/559 nodes reached CoreML). A native `coremltools` mlprogram puts the
  whole graph in one MIL program and avoids the partition — the opposite result.
- **Impl:** `src/core/migan_coreml_inpainter.mm` (Objective-C++, `WMR_AI_MIGAN_COREML`)
  shares the `MiganInpainter` interface with the ORT `.cpp`; `video_processor.cpp`'s
  dispatch is byte-identical. CMake splits `if(WMR_BUILD_AI_MIGAN)` into `if(APPLE)`
  (CoreML + `.mm` + `.mlpackage`) / `else()` (ORT).
- **macOS 14+ required** (the `.mlpackage` targets `minimum_deployment_target=macOS14`).
- **Release shape:** mac arm64 + x86_64 both ship the `.mlpackage` (x86_64 is now a
  tarball, was a bare binary); linux/windows unchanged.

## [1.9.0] - 2026-07-12

### NotebookLM: MI-GAN replaces FSR + LaMa as the default inpainter

MI-GAN (Picsart AI Research, ICCV 2023, **MIT**) replaces both FSR and LaMa as the NotebookLM intricate-scene inpainter, and it is now the **default** — there is no inpaint-method flag; the pipeline always uses **NS for uniform scenes + MI-GAN for intricate scenes** (complexity-gated via `--complexity-threshold`). MI-GAN was missed by the earlier "LaMa is the only viable" eval; a broad re-survey (MAT/FcF/ProPainter/Moebius/MxT/HINT/RETHINED/SD…) found everything else NC-licensed, no-ONNX, no-weights, diffusion-infeasible, or CUDA-only, and MI-GAN beats LaMa on every axis:

| | LaMa (removed) | MI-GAN |
|---|---|---|
| Speed (CPU) | ~1800 ms/frame | **~225 ms** (~8× faster) |
| Model size | 208 MB | **27 MB** (~7× smaller) |
| License | Apache-2.0 code + Places2 weights gray-area | **MIT (code + weights)** |
| Cartoon quality | soft (Places2-trained) | **sharp (GAN)** |

- **No method flag:** `--notebooklm-method` and `--lama-threshold` removed. Just `wmr video in.mp4 --notebooklm -o out.mp4` → NS + MI-GAN automatically.
- **MI-GAN integration:** `src/core/migan_inpainter.{hpp,cpp}` (`#ifdef WMR_AI_MIGAN`, leaked ORT singleton); feeds the whole frame (RGB **uint8** dynamic-res NCHW) + mask (0=hole/255=keep) → uint8 composited result. `--complexity-threshold` (default 15) gates NS↔MI-GAN. FSR + LaMa + the opencv_contrib xphoto dependency removed from the inpaint path (FSR was blurrier + green-artifacted on uniform scenes; LaMa was slower + soft + gray-license).
- **Detector fix:** the explainer-mode rect `(1105,660,131,16)` → `(1085,658,153,20)` — the old one started at the spiral logo's right edge, leaving ~18px of the logo unmasked (NS/FSR/LaMa hid it by blurring; MI-GAN's precise fill exposed it). Cinematic rect was already correct.
- **ONNX Runtime:** official 1.27.1 prebuilt per platform, fetched at CMake configure (SHA256-verified), `IMPORTED` target — zero CI build time (NOT the heavy vcpkg port). macOS Intel = MI-GAN-OFF (no osx-x86_64 ORT) → NS. GPU (CoreML) tested — *slower* via ORT (graph partitioning: 602 ms vs 225 ms CPU); a native coremltools build is a possible future macOS-only optimization.
- **Release shape:** macOS arm64 / Linux / Windows bundle the ORT lib + the 27 MB `migan_pipeline_v2.onnx` (Git LFS, MIT) — Linux/Windows are archives (`.tar.gz`/`.zip`), macOS arm64 a tarball, macOS Intel a single binary (MI-GAN-free). Packages are far smaller than the 1.8.0-plan's 200 MB LaMa.

## [1.7.1] - 2026-07-11

### NotebookLM: inpaint every scene (presence gate removed)

The per-scene presence gate (template-match the mark per scene, skip "absent" ones) false-negatived: on Arcade Anxiety, scenes 15 and 18 were skipped even though the watermark was visibly present, leaving it in the output. Measured with the real embedded template, a faint-but-**present** mark scores 0.34–0.43 — the **same band as a genuinely-absent scene** (0.37–0.42) — so no threshold can separate them.

- **Fix:** inpaint **every** scene. A false negative = a visible watermark (unacceptable); a false positive = inpainting an already-clean ~121×17 patch (imperceptible — FSR/NS just reconstructs the background). Verified on Arcade: 0 skipped, all 42 scenes inpainted; previously-skipped scenes 15 (clean) and 18 (soft on a complexity-125 cartoon — the documented Phase-B limit) now have the watermark removed.
- **Removed** the dead presence-gate code: `NotebookLMDetector::mark_present_in_scene`, `sample_scene_frames`, and the `notebooklm_presence_threshold` config field. The complexity gate still routes FSR vs NS.

### Consolidated release: cross-platform build fixes (first shippable 1.7.x)

1.7.0 consolidated the release into one self-contained package per platform (see below) but never shipped — the consolidated CI build needed four platform fixes, all landed here:

- **macOS x86_64:** install `nasm` (the cold `x64-osx` triplet builds `x264` from source) and build `WMR_NCNN_VULKAN=OFF` (on Apple, NCNN's simplevk does static Vulkan linkage and needs a build-time `libvulkan`, unavailable for x86_64 on the arm64 runner) → **Intel AI is CPU-only**; the arm64 build is the GPU one.
- **Windows:** the project `cmake` step now runs inside the MSVC dev env (`vswhere` + `vcvarsall.bat x64`) so it compiles with `cl.exe` to match the MSVC-built vcpkg deps (the bare step otherwise detected MinGW gcc → link failure), and `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` propagates `/MT` to the `ncnn` subproject to match the `x64-windows-static` deps.
- All four legs (mac arm64/x86_64, linux, windows) + the `tests` job verified green; Windows (~2 h) is the long pole, well under the 6 h cap.

## [1.7.0] - 2026-07-11

### NotebookLM FSR inpaint for intricate backgrounds (kills the NS diamond)

Phase B of the NotebookLM quality roadmap. v1.6.0's NS inpaint left a diamond/envelope PDE artifact on every non-uniform background (intensity propagates from the 4 mask edges, peaks on the diagonals). 1.7.0 routes intricate-background scenes to **FSR** (`cv::xphoto`), which blends cleanly.

- **Per-scene method routing** — `resolve_inpaint_method` (new, pure, unit-tested in `notebooklm_gates`): `auto` (new default) picks FSR for intricate scenes (complexity ≥ `--complexity-threshold`, default 15.0) and NS for uniform ones; `--notebooklm-method {ns|fsr}` forces a method. The v1.6.0 complexity gate was computed but **never wired to dispatch**; this builds the routing (per-scene resolved method threaded into the frame loop).
- **FSR, not NS, for texture** — A/B confirmed FSR removes the diamond and continues the surrounding texture; NS is local (a PDE method) and cannot. SHIFTMAP is dropped (copy-paste artifact).
- **`INPAINT_FSR_FAST`, not `_BEST`** — benchmarked on the ~131×16 mark crop, FSR_BEST is ~1.3 s/frame (endless DCT iterations, infeasible for video) vs FSR_FAST ~64 ms/frame (20× faster) with near-identical quality on a hole this small. Full Neon (9014 frames) processes in ~6 min.
- **Context-aware ROI padding** — FSR reconstructs the hole from the surrounding texture, so it gets a generous 30 px context crop (`kFsrContextPad`); NS keeps the lean `radius+4` crop (it only uses the mask edge, and runs on uniform backgrounds where the diamond is negligible).
- **`WMR_HAS_XPHOTO` guard** — `if(TARGET opencv_xphoto)` links `opencv_xphoto` when the OpenCV build includes contrib (Homebrew yes; vcpkg `contrib` feature). Without xphoto, `auto` collapses to NS for every scene — bit-identical to v1.6.0 (no regression); a one-time warning fires if FSR is explicitly requested.

#### Changed
- **Behavior change:** `--notebooklm-method` default `ns` → `auto` (FSR on intricate backgrounds). Choices `{auto|ns|fsr}` with `CLI::IsMember` validation (was silently accepting any string); SHIFTMAP/LaMa dropped from the choice set.
- `vcpkg.json`: `opencv4` += `contrib` (xphoto/FSR; monolithic but only `opencv_xphoto` links into the binary).
- 7 new `resolve_inpaint_method` unit cases (34 total).

#### Note
FSR is a **partial** fix — it kills the diamond and blends far better than NS, but the fill is still softly blurred on the most intricate backgrounds. True quality (LaMa, ~2.4 s/frame CPU → infeasible as a video default) is reserved for Phase C (optional opt-in).

### Single full-package release per platform

The 4 lean binaries + separate macOS AI tarball are replaced by **one self-contained package per (OS, arch)**, each shipping the FDnCNN AI denoise (NCNN+Vulkan) + FSR. No more lean/full split.

- **`release.yml` 4-leg matrix:** macOS arm64 (native + bundled Vulkan loader/MoltenVK → out-of-the-box GPU), macOS x86_64 (**cross-compiled** on the arm64 runner via `x64-osx` + Rosetta — the old `wmr-macos-x86_64` was arm64-mislabeled, and the only Intel runner `macos-13` was retired), Linux, Windows. `WMR_BUILD_AI_DENOISE=ON` + recursive submodules + `ai-denoise` vcpkg feature on every leg; CPU denoise smoke on all.
- **Vulkan handling:** macOS arm64 bundles the loader + MoltenVK (no system Vulkan → out-of-the-box GPU); macOS **x86_64 is built `WMR_NCNN_VULKAN=OFF` (CPU-only AI)** — on Apple, NCNN's simplevk does *static* Vulkan linkage and needs a build-time `libvulkan`, but there's no x86_64 Vulkan dylib on the arm64 cross-build runner, so Vulkan is compiled out entirely (Intel AI is CPU-only; the arm64 build is the GPU one). Linux, Windows rely on NCNN's `simplevk` runtime `dlopen` (system `vulkan-1.dll`/`libvulkan.so.1` if present, else graceful CPU fallback).
- **New `tests` CI job** (ubuntu, `WMR_BUILD_AI_DENOISE=ON + WMR_BUILD_TESTS=ON`) restores AI + routing test coverage the dev-default-OFF / release-TESTS-OFF gap previously dropped.
- `release` attaches 4 assets + `LICENSE-THIRD-PARTY.md`; the standalone `ai-denoise` job is removed (folded into the matrix + `tests`).

#### Changed
- `LICENSE-AI.md` → `LICENSE-THIRD-PARTY.md` — now accompanies **every** release binary (not just the retired AI tarball); broadened + added the OpenCV / opencv_contrib / xphoto Apache-2.0 notice. NCNN (BSD-3), volk (MIT), KAIR/FDnCNN (MIT) unchanged.

## [1.6.0] - 2026-07-11

### NotebookLM adaptive per-scene inpaint dispatch

Phase A of the NotebookLM quality roadmap. `process_notebooklm` now dispatches **per scene** instead of inpainting every frame:

- **Presence gate** — per scene, template-match the mark on sampled frames; scenes where the mark is absent are written through unmodified (no needless inpaint, no degradation of clean frames). Reuses `NotebookLMDetector::mark_present_in_scene`.
- **Complexity gate** — per scene, a Sobel gradient-energy score around the mark (`notebooklm_gates`: `background_complexity_score`) classifies the background as uniform vs intricate (logged; routing active in Phase B).
- **ROI crop** — inpaint a padded crop around the mark (not the full frame): faster, smaller visible area.
- Removal is still NS-only; clean-frame copy / `cv::xphoto` SHIFTMAP (Phase B) and LaMa (Phase C, optional) are reserved behind `InpaintMethod::ShiftMap`/`LaMa`.

#### Changed
- `InpaintMethod` enum: `ShiftMap` (+ `LaMa` behind `WMR_AI_LAMA`).
- `VideoWatermarkConfig`: `notebooklm_method`, `notebooklm_complexity_threshold`, `notebooklm_presence_threshold`.
- CLI: `--notebooklm-method {ns|shiftmap|lama}`, `--complexity-threshold`.
- New `src/video/notebooklm_gates.{hpp,cpp}` (VideoReader-free gate logic; unit-tested) + `tests/unit/notebooklm_gates_test.cpp`.
- vcpkg.json version drift fixed (was stale at 1.4.0).

#### Note
A temporal reverse-alpha "recovery" method was investigated and **ruled out** — the NotebookLM mark is adaptive (α≈0) with no mathematical inverse. Remaining quality upgrades are spatial (Phase B: clean-frame copy + SHIFTMAP; Phase C: optional LaMa ONNX).

## [1.5.0] - 2026-07-10

### NotebookLM video watermark removal

New `--notebooklm` mode removes the NotebookLM rainbow logo + "NotebookLM" wordmark from generated videos (cinematic, explainer, short-portrait exports).

- **Detection** (`src/video/notebooklm_detector.cpp`): template matching — multi-scale `|TM_CCOEFF_NORMED|` against each sampled frame, keep the best. Polarity-invariant (handles the adaptive light-on-dark / dark-on-light mark) and robust across scene cuts, where an earlier temporal-median-contrast detector failed. The detected bbox snaps to user-measured exact coordinates per known export mode.
- **Removal**: per-frame Navier-Stokes `cv::inpaint` over the mark bbox (dilated), reusing the existing inpaint primitive. Reverse alpha-blend does **not** apply — the NotebookLM mark is semi-transparent, color-adaptive, and H.264-compressed, so it is not a reversible constant-alpha overlay.
- **CLI**: `wmr video in.mp4 -o out.mp4 --notebooklm` (auto-detect); `--rect x,y,w,h` manual override for edge cases.
- **Known limitation**: on complex/textured backgrounds (e.g. explainer mode), spatial inpaint fabricates the region from its boundary — usable but imperfect. A temporal reverse-alpha method that recovers the true background is planned.

#### Changed
- `VideoProfile` gains `NotebookLM`; `VideoWatermarkConfig` gains `notebooklm_rect`.
- New embedded asset `notebooklm_mark_png` (98×14 grayscale template) in `assets/embedded_assets.hpp`.

## [1.4.0] - 2026-06-29

### Standalone macOS AI Binary

The `wmr-macos-arm64-ai` artifact (deferred in 1.3.0) now ships and runs on a clean macOS install.

#### Added
- `wmr-macos-arm64-ai.tar.gz` release artifact — bundles the Vulkan **loader** (`libvulkan.1.dylib`) + **MoltenVK** (`libMoltenVK.dylib`) + an ICD manifest next to the binary, so the Metal GPU driver travels with it. No Vulkan SDK, Homebrew, or MoltenVK needed at runtime. Layout: `wmr` (launcher) + `wmr.bin` (binary) + `lib/`. The `wmr` launcher sets `VK_ICD_FILENAMES` to the bundled manifest, then `exec`s `wmr.bin`.
- `scripts/bundle_macos_vulkan.sh` — rewrites the binary's `libvulkan` load command to `@rpath` + adds an `@loader_path/lib` rpath, writes a co-located ICD manifest (`library_path` relative to itself), ad-hoc re-signs (Apple Silicon kills stale-signed Mach-Os), and emits the launcher. Used by CI; works locally too.
- The `ai-denoise` CI job now installs `vulkan-loader` (the source of `libvulkan` — `molten-vk` ships only `libMoltenVK`), bundles the dylibs, and verifies the extracted tarball launches and runs a denoise (via the launcher, forcing CPU with `VK_ICD_FILENAMES=/nonexistent` since GitHub's paravirtualized macOS GPU can't run MoltenVK's `vkCreateInstance`; the GPU path is verified out-of-band on real Apple Silicon). The launcher respects a pre-set `VK_ICD_FILENAMES`. Re-enabled on tag pushes and re-coupled to the `release` job, so the AI tarball ships with every release.

#### Fixed
- ncnn/Vulkan teardown crash: `wmr` segfaulted (EXC_BAD_ACCESS in `ncnn::VulkanDevice::vkdevice()`) on process exit whenever the GPU path ran, because the `NcnnDenoiser` process-singleton's `~ncnn::Net` destructor ran during C++ static teardown *after* ncnn's global Vulkan device was already torn down. The singleton is now an intentionally-leaked heap instance (`WatermarkEngine::denoiser()`) so its destructor never runs at exit — the standard pattern for a process singleton that owns a GL/Vulkan context. Per-image output was always saved; the fix makes the exit code clean (was 139/SIGSEGV). Surfaced now because bundling made the GPU path reliable (the CPU fallback path never created the device).

## [1.3.0] - 2026-06-28

### FDnCNN AI Denoise (optional) — Still-Image Residual Cleanup

#### Added
- FDnCNN AI denoiser (NCNN + Vulkan, CPU fallback) as an optional residual-cleanup method after reverse alpha blending, ported from allenk/GeminiWatermarkTool (MIT). Original model from cszn/KAIR (MIT).
- `WMR_BUILD_AI_DENOISE` CMake option (OFF by default) — when ON, AI is the default still-image cleanup with automatic Gaussian fallback on init failure.
- `NcnnDenoiser` module (`src/core/ai_denoise.{hpp,cpp}`) + `src/core/ai_denoise_model.cpp` + `src/core/ncnn_shim.hpp`, all `#ifdef WMR_AI_DENOISE`-guarded.
- `--denoise {ai|soft|ns|telea|off}`, `--sigma`, `--strength`, `--radius` flags on `remove`/`visible` (AI-only; absent from the lean OFF build, which keeps `--inpaint-strength` as the sole cleanup knob).
- `WatermarkEngine::remove_watermark_detected` `InpaintConfig` overload (the `float` overload forwards for backward compatibility).
- `InpaintMethod::AiDenoise` (guarded in-enum); `InpaintConfig::sigma`.
- `[aidenoise]` ctest tag (model load, synthetic residual, masked blend, Gaussian fallback) — runs only on the ON build.
- New `LICENSE-AI.md` at repo root (NCNN BSD-3-Clause + volk MIT + KAIR/FDnCNN MIT + allenk conversion credit) shipped with the AI binary.
- New `ai-denoise` CI job producing the `wmr-macos-arm64-ai` release artifact (macOS arm64 only for the first AI release; x86_64/Linux/Windows AI builds are future work).

#### Build
- NCNN built from a git submodule at `external/ncnn/ncnn-20260113-src`; volk supplied by the vcpkg `ai-denoise` manifest feature (NOT a default dependency — lean binaries stay AI-free).
- Adds ~6.8 MB of embedded-model headers (`assets/model_core.{mem.h,id.h}`), committed so the AI CI job builds from a clean checkout without a network fetch. Provenance: headers captured from a one-time allenk/GeminiWatermarkTool `ENABLE_AI_DENOISE=ON` build (its `ncnn2mem` step); model bytes are upstream's converted weights.
- `scripts/build.sh` AI mode: `WMR_AI_DENOISE=1` (inits the submodule, adds the `vulkan-volk`/`molten-vk` Homebrew deps, passes `-DWMR_BUILD_AI_DENOISE=ON`).
- The 4-job default release matrix is untouched and AI-free (R7): no submodules, no `WMR_BUILD_AI_DENOISE`, no `ai-denoise` vcpkg feature.

#### Out of scope
- Video AI denoise — the video pipeline stays alpha-only (no inpaint, no AI).

## [1.2.0] - 2026-06-27

### Still-Image V2 (Gemini 3.5) Watermark Parity

#### Added
- `WatermarkVariant {V1, V2}` (`src/core/types.hpp`) — still-image profile generations, default V2. Separate from video `VideoVariant`.
- `get_watermark_config(W,H,variant)` + `v2_small_config_from_dims` — V2 large {192,192,96}; V2 small 36×36 with aspect-aware margin (ported verbatim from upstream allenk/GeminiWatermarkTool v0.3.1).
- V2-aware `WatermarkEngine::detect_watermark` (6-arg) / `remove_watermark` (3-arg) — default V2 with auto V2→V1 fallback on miss. The V2 alpha flows through the existing `custom_alpha` channel; `blend_modes` is unchanged.
- ±3px NCC snap refinement for V2+Small in `NccDetector::detect` (trusted iff spatial NCC ≥ 0.60), via a new trailing `enable_snap` param.
- `--legacy` / `--no-legacy` flags on `remove`, `visible`, `detect` (still subcommands) and batch. `--legacy` pins V1; `--no-legacy` pins V2 and disables fallback; both → exit 2. Video `--legacy` (Veo-text) is unchanged (CLI11-scoped per subcommand).
- New `[v2]` ctest tag: synthesized Gemini 3.5 round-trip (≤1 LSB mean), V2 small + snap (36×36 region), and V1-legacy-default tests.

#### Changed
- Still-image default profile flipped V1 → V2 (with auto fallback). Legacy 4-arg `detect_watermark` / 2-arg `remove_watermark` inline overloads keep routing to V1, so the video pipeline and existing tests are provably unchanged.
- Video pipeline, Veo, NotebookLM, SynthID — out of scope, unchanged.

#### Build — robust macOS/Homebrew workflow (survives `brew upgrade`)
- `scripts/build.sh`: self-healing build helper — verifies required Homebrew formulas, auto-wipes + reconfigures when a cached dependency path has vanished after an upgrade, configures against the stable `/opt/homebrew/opt/…` symlinks, then builds + tests.
- `cmake/FindFFMPEG.cmake`: prefer `FFMPEG_ROOT` (stable opt symlink) over pkg-config's versioned Cellar realpath, so the cached FFmpeg path survives an upgrade.
- `CMakePresets.json`: `mac-homebrew-Release`/`-Debug` presets (system libs, no vcpkg).
- `CMakeLists.txt`: synthesize the `FFTW3::fftw3f` imported target from Homebrew's variable-only fftw3 config (no-op under vcpkg) so the test target links.
- `tests/CMakeLists.txt`: exclude unused `scene_detector.cpp` from the test link (it pulled in unlinked FFmpeg via `VideoReader`).
- Test suite needs Catch2 (`brew install catch2`); `scripts/build.sh` verifies deps.

## [1.1.0] - 2026-06-02

### Phase 7: Scene Detection and Splitting — COMPLETE

#### Added
- `SceneDetector` class (`src/video/scene_detector.hpp/cpp`) — combined BGR histogram + pixel difference scene boundary detection:
  - Downsamples frames to longest-side 320px, preserves BGR color
  - Per-channel BGR Bhattacharyya distance (max across channels) + mean absolute pixel difference (MAD)
  - Combined metric: `max(per_channel_bhatt, mad)` — catches both chromatic and structural changes
  - Configurable threshold (default 0.30) and minimum scene length (15 frames)
  - Short scene merging into predecessor
  - Owns its own `VideoReader` — main reader stays pristine for processing
- `--scenes` flag on `video` subcommand — splits video into separate MP4 files at scene boundaries
- `--scene-threshold` option — scene cut sensitivity 0.0-1.0 (default 0.3)
- Scene splitting pipeline: boundary detection → single watermark detection → multi-file output with per-scene audio trimming
- `VideoWriter::copy_audio_range()` — seek-based audio range copy with PTS offset subtraction for clean scene-boundary alignment
- Production-ready split files: I-frame at start, audio trimmed to scene range, correct container duration, independently playable
- Output naming: `<stem>_<NNN>.mp4` with dynamic zero-padding; `-o` specifies directory (defaults to `<input>_scenes/`)
- CLI validation: `--scenes` rejects file output, creates directory automatically

## [1.0.0] - 2026-05-31

### Phase 6: Video Watermark Removal + CLI Polish — COMPLETE

#### Fixed
- Video watermark removal now uses pure reverse alpha blend (`remove_watermark_alpha_only`) instead of alpha blend + Gaussian inpaint — eliminates blur/diamond artifacts on both Gemini and Veo
- All frames are now processed when shot detection confirms the watermark — previously occlusion gate (NCC < 0.35) skipped frames; now falls back to shot anchor position for undetected frames
- Integrated upstream GeminiWatermarkTool V2 diamond alpha maps (36x36 and 96x96) for more accurate Gemini video removal
- Added `correct_alpha_for_background()` to recover true alpha from captures on non-black backgrounds

#### Changed
- Video pipeline: `remove_watermark_detected` → `remove_watermark_alpha_only` for lossless frame restoration
- Detection mode no longer skips frames — uses shot anchor as fallback when per-frame NCC is low

#### Added
- `VideoReader` class (`src/video/video_reader.hpp/cpp`) — FFmpeg demux+decode pipeline with seeking and frame counting
- `VideoWriter` class (`src/video/video_writer.hpp/cpp`) — FFmpeg encode pipeline (libx264, CRF 14, High profile) with audio passthrough:
  - Audio streams created before MP4 header write (valid moov atom)
  - Fresh input context for audio packet copy with timestamp rescaling
  - BGR24→YUV420P colorspace conversion via swscale
- `VideoProcessor` class (`src/video/video_processor.hpp/cpp`) — frame-by-frame watermark removal:
  - Shot-level NCC detection: samples frames across first 90% of video, takes median position/confidence
  - Per-frame occlusion gate: skips frames where watermark not reliably detected
  - Position refinement: falls back to shot anchor if detection drifts beyond tolerance
  - Frame dimension guard against corrupt seek artifacts
  - Progress output with fps and ETA
- `video` CLI subcommand: `wmr video input.mp4 -o output.mp4` with `--legacy`, `--variant`, `--crf`, `--preset`, `--codec`, `--force` options
- Codebook-free SynthID removal via `NoiseResidualSubtractor` (`src/synthid/noise_residual_subtractor.hpp/cpp`):
  - Estimates carrier from bilateral filter noise residual
  - `--codebook-free` flag as alternative to `--codebook`
- `cmake/FindFFMPEG.cmake` — cross-platform FFmpeg discovery via pkg-config / FFMPEG_ROOT (covers Homebrew and system package managers)
- CLI header with version, description, GitHub URL, and copyright
- Contextual subcommand help: shows subcommand-specific help when required args are missing (e.g. `wmr video`)
- Version output includes GitHub URL

#### Changed
- CMake links FFmpeg via imported targets (`FFMPEG::avformat` etc.) instead of variable-based linking
- `vcpkg.json` version bumped to 0.2.0
- Project version bumped to 0.2.0
- Single-image subcommands (`visible`, `synthid`, `remove`) now require `-o` explicitly — no default overwrite
- Batch processing defaults to `cleaned/` subdirectory instead of modifying originals
- Purged large codebook files (>100MB) from git history, excluded via `.gitignore`
- `.gitignore` updated to exclude HF datasets, generated codebooks, temp analysis outputs

### Phase 5: Unified CLI + Test Suite — COMPLETE

#### Added
- CLI restructured with CLI11 subcommands: `remove`, `detect`, `visible`, `synthid`, `build-codebook`
- Batch processing module (`src/cli/batch_processor.hpp/cpp`) — directory scanning with optional `--recursive`, parallel-safe
- `BatchResult` struct tracking total/succeeded/failed/skipped counts
- Catch2 v3 test suite with 17 tests, 54 assertions (all passing):
  - Unit tests: blend_modes (3), fft_context (4), spectral_codebook (4), inpaint (3)
  - Integration tests: visible_pipeline (3, 2 SKIP in build dir, pass from project root)
- Tests linked via `tests/CMakeLists.txt` with `catch_discover_tests()` and CTest integration
- Build option `WMR_BUILD_TESTS` (default ON) to toggle test building

### Phase 4: SynthID Detection + Codebook Builder — COMPLETE

#### Added
- `SynthidDetector` class (`src/detection/synthid_detector.hpp/cpp`) — 4-method Bayesian detection:
  - Noise correlation via bilateral filter denoise + NCC of noise spectrum vs profile
  - Carrier phase matching via element-wise cosine of phase differences
  - Structure ratio: energy at carrier bins vs total
  - Multi-scale consistency: phase coherence at 1x, 0.5x, 0.25x scales
  - Weighted fusion: noise_corr×0.35 + carrier_phase×0.35 + structure×0.15 + multi_scale×0.15
  - Configurable threshold (default 0.50)
- `CodebookBuilder` class (`src/synthid/codebook_builder.hpp/cpp`) — build spectral codebooks from reference images:
  - Per-channel FFT magnitude/phase accumulation
  - Automatic resolution bucketing
  - Consistency computation (std dev across samples)
  - Quality gate: warns on <3 samples per resolution

### Phase 3: SynthID Spectral Infrastructure — COMPLETE

#### Added
- `FftContext` class (`src/core/fft_context.hpp/cpp`) — FFTW3 wrapper with plan caching:
  - Forward/inverse 2D FFT with CV_32FC1/CV_32FC2 interop
  - Magnitude, phase, and polar reconstruction utilities
  - Plan caching keyed on (rows, cols, direction) with dummy arrays for FFTW_MEASURE safety
- `SpectralProfile` struct in `src/core/types.hpp` — per-resolution FFT data (magnitude, phase, consistency per BGR channel)
- `SpectralCodebook` class (`src/synthid/spectral_codebook.hpp/cpp`) — JSON-based codebook persistence:
  - Save/load with nearest-resolution fallback
  - `--codebook` CLI flag for specifying codebook path
- `CodebookSubtractor` class (`src/synthid/codebook_subtractor.hpp/cpp`) — multi-pass spectral subtraction:
  - Aggressive→moderate→gentle removal schedule
  - `--synthid-strength` CLI flag (0.0–2.0, default 1.0)
- `fftw3f` linked via vcpkg, FFTW3::fftw3f CMake target

#### Fixed
- SpectralProfile aggregate init bug: explicit field assignment prevents misaligned brace initialization
- FFTW_MEASURE input corruption: dummy arrays prevent plan creation from overwriting real data
- OpenCV `cv::cos` (nonexistent) replaced with element-wise `std::cos` loop in carrier phase matching

### Phase 2: Visible Watermark Detection + Inpainting — COMPLETE

#### Added
- `DetectionResult` struct in `src/core/types.hpp` — detection result with confidence scores, region, and per-stage scores
- `NccDetector` class (`src/detection/ncc_detector.hpp/cpp`) — three-stage NCC detection pipeline:
  - Stage 1: Spatial NCC via template matching with circuit breaker at 0.25
  - Stage 2: Gradient NCC via Sobel-filtered magnitude matching
  - Stage 3: Variance analysis comparing watermark region to reference region
  - Heuristic fusion: spatial×0.50 + gradient×0.30 + variance×0.20
  - Detection threshold: confidence ≥ 0.35
- `InpaintMethod` enum and `InpaintConfig` struct in `src/core/inpaint.hpp`
- `inpaint_residual()` function (`src/core/inpaint.hpp/cpp`) — three traditional inpainting methods:
  - Gaussian soft inpaint with gradient-weighted mask
  - TELEA inpaint (cv::inpaint INPAINT_TELEA)
  - Navier-Stokes inpaint (cv::inpaint INPAINT_NS)
  - Configurable strength, radius, and padding
- `opencv_photo` linked for cv::inpaint support
- WatermarkEngine integration: `detect_watermark()`, `remove_watermark_detected()`, `inpaint_residual()` methods
- CLI updated: default flow is now detect→remove→inpaint; `--force` skips detection; `--detect-only` reports results
- Verified: 80% detection confidence on test image, successful removal with Gaussian inpainting (9671 active pixels)

## [0.1.0] - 2026-05-28

### Phase 1: Visible Watermark Removal

#### Added
- C++20 project structure with CMake build system (CMakePresets.json, vcpkg.json)
- `WatermarkEngine` class — reverse alpha blending for visible watermark removal
- `blend_modes` module — alpha map calculation and forward/reverse alpha blending
- Embedded PNG assets (48x48 and 96x96 background captures) in `assets/embedded_assets.hpp`
- CLI via CLI11: `wmr input.png -o output.png` with `--force`, `--force-small`, `--force-large`, `-v` flags
- Auto-detection of watermark size based on image dimensions
- Support for PNG, JPEG, WebP output formats with quality preservation
