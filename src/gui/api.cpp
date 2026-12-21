#include "gui/api.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/macos_bundle.hpp"
#include "detection/still_geometry.hpp"  // kStillPresetNames
#include "gui/update.hpp"                // update_info (page's update notice)
#include "gui/image_sniff.hpp"

#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif

namespace wmr::gui {
namespace {

using nlohmann::json;

// Upload caps (spec "Upload and resource caps"). The 1 GiB request cap itself
// is GuiServer's set_payload_max_length; the queue cap and the aggregate
// storage gate live inside JobManager::create_job.
constexpr std::size_t kMaxFileBytes = 200ull * 1024 * 1024;  // exactly 200 MiB
constexpr int kJobMaxFiles = 100;
constexpr long long kJobMaxBytes = 1024ll * 1024 * 1024;  // 1 GiB per job

// The corrected 5-directive CSP (spec erratum 2026-09-12: without
// connect-src 'self' the fallback to default-src 'none' blocked every
// same-origin API call). Only the HTML document carries it; the CSP has no
// effect on js/css subresources fetched with their own types.
constexpr const char* kCsp =
    "default-src 'none'; img-src 'self'; script-src 'self'; style-src 'self'; "
    "connect-src 'self'";

const char* status_str(JobStatus s) {
    switch (s) {
        case JobStatus::Queued: return "queued";
        case JobStatus::Running: return "running";
        case JobStatus::Done: return "done";
        case JobStatus::Failed: return "failed";
        case JobStatus::Cancelled: return "cancelled";
    }
    return "queued";
}

const char* outcome_str(FileOutcome o) {
    switch (o) {
        case FileOutcome::Pending: return "pending";
        case FileOutcome::Removed: return "removed";
        case FileOutcome::NoWatermark: return "no-watermark";
        case FileOutcome::Failed: return "failed";
        case FileOutcome::NotRun: return "not-run";
    }
    return "pending";
}

// The one error envelope: {"error":{"code":"<stable_snake_case>","message":"..."}}
void send_error(httplib::Response& res, int status, const std::string& code,
                const std::string& message) {
    res.status = status;
    res.set_content(json{{"error", {{"code", code}, {"message", message}}}}.dump(),
                    "application/json");
}

// bbox/score/geometry_source (and variant/error) are null until they exist:
// spec pins them null for pending, no-watermark, failed, and not-run files.
json file_json(const GuiFile& f) {
    json j;
    j["index"] = f.index;
    j["name"] = f.name;
    j["outcome"] = outcome_str(f.outcome);
    j["forced"] = f.forced;  // the UI's "removed (forced)" badge (spec outcome table)
    if (f.bbox)
        j["bbox"] = json::array({f.bbox->x, f.bbox->y, f.bbox->width, f.bbox->height});
    else
        j["bbox"] = nullptr;
    j["score"] = f.outcome == FileOutcome::Removed ? json(f.score) : json(nullptr);
    j["geometry_source"] = f.geometry_source.empty() ? json(nullptr) : json(f.geometry_source);
    j["variant"] = f.variant.empty() ? json(nullptr) : json(f.variant);
    j["error"] = f.error.empty() ? json(nullptr) : json(f.error);
    // Whether the original bytes are downloadable (kind=original 404s without
    // it). The UI's forced-row size synthesis keys on this: forced rows carry
    // no bbox, so the client synthesizes the size from the original image's
    // dimensions.
    j["has_orig"] = f.has_orig;
    // Forced rows only: the px size the engine's size rule erased.
    j["mark_size"] = f.mark_size > 0 ? json(f.mark_size) : json(nullptr);
    j["passes"] = f.outcome == FileOutcome::Removed ? json(f.passes) : json(0);
    j["effective_passes"] =
        f.outcome == FileOutcome::Removed ? json(f.effective_passes) : json(0.0f);
    j["residual_cleaned"] = f.outcome == FileOutcome::Removed && f.residual_cleaned;
    return j;
}

json snapshot_json(const JobSnapshot& s) {
    json j;
    j["job_id"] = s.id;
    j["status"] = status_str(s.status);
    j["created_at"] = static_cast<std::int64_t>(s.created);
    j["queue_position"] = s.queue_position;
    j["current_file_index"] = s.current_file_index;
    j["files"] = json::array();
    for (const auto& f : s.files) j["files"].push_back(file_json(f));
    return j;
}

#ifdef __APPLE__
std::optional<json> macos_app_json() {
    const CliLinkStatus st = current_cli_link_status();
    if (!st.in_app_bundle) return std::nullopt;
    return json{
        {"in_applications", st.location == AppLocation::Applications},
        {"location", app_location_str(st.location)},
        {"bundle_path", st.bundle_path.string()},
        {"cli_status", cli_link_state_str(st.state)},
        {"cli_link", st.link_path.string()},
        {"cli_target", st.current_target.empty() ? json(nullptr) : json(st.current_target.string())},
    };
}
#endif

// A UI view that is not embedded (pre-Task-7 build state): plain 404.
void serve_view(httplib::Response& res, std::string_view bytes, std::string_view mime,
                bool with_csp) {
    if (bytes.empty()) {
        res.status = 404;
        return;
    }
    res.set_content(std::string(bytes), std::string(mime));
    if (with_csp) res.set_header("Content-Security-Policy", kCsp);
}

// The name with any trailing ".ext" removed ("photo.png" -> "photo";
// ".hidden" keeps its leading dot; no-dot names pass through).
std::string stem_of(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return name;
    return name.substr(0, dot);
}

// Download name: sanitized stem, then _2/_3/... on a same-stem collision with
// an EARLIER file in the same job, then _clean (cleaned only), then the
// server-side sniffed extension. Spec "Storage naming".
std::string download_name(const JobSnapshot& job, const GuiFile& f, bool cleaned) {
    const std::string stem = stem_of(sanitize_filename(f.name, f.index));
    int same = 0;
    for (const auto& other : job.files) {
        if (other.index == f.index) continue;
        if (other.index < f.index
            && stem_of(sanitize_filename(other.name, other.index)) == stem)
            ++same;
    }
    std::string out = stem;
    if (same > 0) out += "_" + std::to_string(same + 1);
    if (cleaned) out += "_clean";
    out += "." + f.orig_ext;
    return out;
}

bool read_file_bytes(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff sz = in.tellg();
    if (sz < 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        const auto n = static_cast<std::streamsize>(sz);
        in.read(out.data(), n);
        if (!in || in.gcount() != n) return false;
    }
    return true;
}

std::uint32_t crc32_ieee(const void* data, std::size_t len) {
    static const std::array<std::uint32_t, 256> kTable = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int b = 0; b < 8; ++b)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < len; ++i)
        crc = kTable[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void append_u16(std::string& buf, std::uint16_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void append_u32(std::string& buf, std::uint32_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

struct ZipEntry {
    std::string name;
    std::string data;
};

// Zero-dependency standard PKZIP (ZIP32) STORE-mode archive builder.
// Returns std::nullopt if the archive would exceed 32-bit ZIP limits.
std::optional<std::string> build_store_zip(const std::vector<ZipEntry>& entries) {
    constexpr std::uint16_t kVersion = 20;      // PKZIP 2.0
    constexpr std::uint16_t kFlagUtf8 = 0x0800; // EFS: UTF-8 filename encoding
    constexpr std::uint16_t kMethodStore = 0;   // STORE (no compression)
    constexpr std::uint16_t kDosTime = 0x0000;  // 00:00:00
    constexpr std::uint16_t kDosDate = 0x0021;  // 1980-01-01
    constexpr std::uint64_t kZip32Max = 0xFFFFFFFFull;

    if (entries.size() >= 0xFFFFu) return std::nullopt;

    std::uint64_t total_local = 0;
    std::uint64_t total_cd = 0;
    for (const auto& e : entries) {
        if (e.name.size() > 0xFFFFu || e.data.size() >= kZip32Max)
            return std::nullopt;
        const std::uint64_t local_rec = 30ull + e.name.size() + e.data.size();
        const std::uint64_t cd_rec = 46ull + e.name.size();
        if (local_rec > kZip32Max - total_local) return std::nullopt;
        total_local += local_rec;
        if (cd_rec > kZip32Max - total_cd) return std::nullopt;
        total_cd += cd_rec;
    }
    if (total_cd > kZip32Max - total_local) return std::nullopt;
    const std::uint64_t total_size = total_local + total_cd + 22ull;
    if (total_size >= kZip32Max) return std::nullopt;

    std::string zip;
    zip.reserve(static_cast<std::size_t>(total_size));

    std::vector<std::uint32_t> local_offsets;
    std::vector<std::uint32_t> crcs;
    local_offsets.reserve(entries.size());
    crcs.reserve(entries.size());

    for (const auto& e : entries) {
        const auto offset = static_cast<std::uint32_t>(zip.size());
        const std::uint32_t crc = crc32_ieee(e.data.data(), e.data.size());
        const auto data_size = static_cast<std::uint32_t>(e.data.size());
        const auto name_len = static_cast<std::uint16_t>(e.name.size());
        local_offsets.push_back(offset);
        crcs.push_back(crc);

        append_u32(zip, 0x04034b50u);  // Local file header signature
        append_u16(zip, kVersion);     // Version needed to extract
        append_u16(zip, kFlagUtf8);    // General purpose bit flag (UTF-8)
        append_u16(zip, kMethodStore); // Compression method (STORE)
        append_u16(zip, kDosTime);     // Last mod file time
        append_u16(zip, kDosDate);     // Last mod file date
        append_u32(zip, crc);          // CRC-32
        append_u32(zip, data_size);    // Compressed size
        append_u32(zip, data_size);    // Uncompressed size
        append_u16(zip, name_len);     // File name length
        append_u16(zip, 0);            // Extra field length
        zip.append(e.name);
        zip.append(e.data);
    }

    const auto cd_offset = static_cast<std::uint32_t>(zip.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        const auto data_size = static_cast<std::uint32_t>(e.data.size());
        const auto name_len = static_cast<std::uint16_t>(e.name.size());

        append_u32(zip, 0x02014b50u);      // Central directory file header signature
        append_u16(zip, kVersion);         // Version made by
        append_u16(zip, kVersion);         // Version needed to extract
        append_u16(zip, kFlagUtf8);        // General purpose bit flag (UTF-8)
        append_u16(zip, kMethodStore);     // Compression method (STORE)
        append_u16(zip, kDosTime);         // Last mod file time
        append_u16(zip, kDosDate);         // Last mod file date
        append_u32(zip, crcs[i]);          // CRC-32
        append_u32(zip, data_size);        // Compressed size
        append_u32(zip, data_size);        // Uncompressed size
        append_u16(zip, name_len);         // File name length
        append_u16(zip, 0);                // Extra field length
        append_u16(zip, 0);                // File comment length
        append_u16(zip, 0);                // Disk number start
        append_u16(zip, 0);                // Internal file attributes
        append_u32(zip, 0);                // External file attributes
        append_u32(zip, local_offsets[i]); // Relative offset of local header
        zip.append(e.name);
    }
    const auto cd_size = static_cast<std::uint32_t>(zip.size()) - cd_offset;
    const auto count = static_cast<std::uint16_t>(entries.size());

    append_u32(zip, 0x06054b50u); // End of central directory signature
    append_u16(zip, 0);           // Number of this disk
    append_u16(zip, 0);           // Disk where central directory starts
    append_u16(zip, count);       // Total entries on this disk
    append_u16(zip, count);       // Total entries in central directory
    append_u32(zip, cd_size);     // Size of central directory
    append_u32(zip, cd_offset);   // Offset of start of central directory
    append_u16(zip, 0);           // ZIP file comment length

    return zip;
}

}  // namespace

std::string sanitize_filename(const std::string& name, int fallback_index) {
    // Baseline: basename only (both separators; the client controls the whole
    // string and never builds a path on our side, but the download name must
    // not carry one).
    std::size_t base = 0;
    for (std::size_t i = 0; i < name.size(); ++i)
        if (name[i] == '/' || name[i] == '\\') base = i + 1;

    std::string out;
    out.reserve(name.size() - base);
    for (std::size_t i = base; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (c < 0x20 || c == 0x7f) continue;  // control characters
        if (name[i] == '/' || name[i] == '\\' || name[i] == ':' || name[i] == '?'
            || name[i] == '*' || name[i] == '"' || name[i] == '\'' || name[i] == '<'
            || name[i] == '>' || name[i] == '|')
            continue;
        out += name[i];
    }

    // Windows reserved stems (CON, PRN, AUX, NUL, COM1-9, LPT1-9), matched on
    // the stem before the first dot, case-insensitively: suffixed "_".
    static const char* kReserved[] = {"CON",  "PRN",  "AUX",  "NUL",
                                      "COM1", "COM2", "COM3", "COM4", "COM5",
                                      "COM6", "COM7", "COM8", "COM9",
                                      "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
                                      "LPT6", "LPT7", "LPT8", "LPT9"};
    const std::size_t first_dot = out.find('.');
    const std::string stem = out.substr(0, first_dot);
    std::string upper;
    upper.reserve(stem.size());
    for (char ch : stem)
        upper += static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch);
    for (const char* r : kReserved) {
        if (upper == r) {
            out.insert(first_dot == std::string::npos ? out.size() : first_dot, 1, '_');
            break;
        }
    }

    // Cap at 120 bytes without splitting a UTF-8 sequence.
    if (out.size() > 120) {
        std::size_t cut = 120;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
        out.resize(cut);
    }

    if (out.empty()) return "image" + std::to_string(fallback_index);
    return out;
}

std::string pct_encode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '.' || c == '_' || c == '-') {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0xF];
        }
    }
    return out;
}

std::string mime_for(const std::string& ext) {
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "webp") return "image/webp";
    return "application/octet-stream";
}

void register_routes(httplib::Server& svr, const std::string& token,
                     JobManager& jobs, const ApiFeatures& features,
                     const EmbeddedUi& ui,
                     const std::function<void()>& request_shutdown) {
    const std::string p = "/" + token;

    // --- UI: three separate resources; 404 until Task 7 embeds them ---
    // ui/features are captured BY VALUE: callers may pass temporaries (a
    // route lambda must never dangle), and both are trivial copies (three
    // string_views into static asset bytes / one bool).
    svr.Get(p + "/", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.html, EmbeddedUi::html_mime, /*with_csp=*/true);
    });
    svr.Get(p + "/app.js", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.js, EmbeddedUi::js_mime, /*with_csp=*/false);
    });
    svr.Get(p + "/style.css", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.css, EmbeddedUi::css_mime, /*with_csp=*/false);
    });
    // The app icon: the real 96px V2 watermark mask rendered in amber on the
    // teal tile, its bottom-right quarter dissolving (the removal story).
    // PNG set (32/96/touch) rendered from the calibrated mask by
    // scripts/make_icon.py; relative hrefs in the head resolve against
    // /<token>/, so img-src 'self' holds with zero CSP changes, and the
    // un-tokened /favicon.ico root stays a 404 by design.
    svr.Get(p + "/favicon-32.png", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.favicon32, EmbeddedUi::png_mime, /*with_csp=*/false);
    });
    svr.Get(p + "/favicon-96.png", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.favicon96, EmbeddedUi::png_mime, /*with_csp=*/false);
    });
    svr.Get(p + "/apple-touch-icon.png", [ui](const httplib::Request&, httplib::Response& res) {
        serve_view(res, ui.touch_png, EmbeddedUi::png_mime, /*with_csp=*/false);
    });

    svr.Get(p + "/api/version",
            [features](const httplib::Request&, httplib::Response& res) {
                json j;
                j["version"] = APP_VERSION;
                j["features"] = json{{"denoise_ai", features.denoise_ai}};
                j["presets"] = json::array();
                for (const char* name : kStillPresetNames)  // single source
                    j["presets"].push_back(name);
                // Update notice data (only when the check is compiled in,
                // not opted out, and was started by run_gui; the test
                // fixture never starts it, so tests see no update key and
                // touch no network).
                if (const UpdateInfo u = update_info(); u.enabled) {
                    j["update"] = json{{"known", u.known},
                                       {"newer", u.newer},
                                       {"current", u.current},
                                       {"latest", u.latest},
                                       {"url", UpdateInfo::url}};
                }
#ifdef __APPLE__
                if (auto ma = macos_app_json()) j["macos_app"] = std::move(*ma);
#endif
                res.set_content(j.dump(), "application/json");
            });

    // macOS .app CLI symlink management (opt-in from the Web UI footer).
    // Never runs automatically; only active when running from a macOS .app bundle.
    svr.Post(p + "/api/macos/cli-link",
             [](const httplib::Request& req, httplib::Response& res) {
#ifndef __APPLE__
                 (void)req;
                 send_error(res, 404, "not_applicable",
                            "CLI link management is only available in the macOS app bundle");
#else
                 if (!current_cli_link_status().in_app_bundle) {
                     send_error(res, 404, "not_applicable",
                                "CLI link management is only available in the macOS app bundle");
                     return;
                 }
                 std::string action;
                 try {
                     auto body = json::parse(req.body);
                     if (body.is_object() && body.contains("action") && body["action"].is_string()) {
                         action = body["action"].get<std::string>();
                     }
                 } catch (...) {
                     send_error(res, 400, "invalid_json", "request body must be JSON");
                     return;
                 }
                 if (action != "install" && action != "uninstall") {
                     send_error(res, 400, "invalid_option",
                                "action must be \"install\" or \"uninstall\"");
                     return;
                 }

                 const CliLinkResult r = (action == "install")
                     ? install_cli_link(/*force=*/false, /*allow_gui_auth=*/true)
                     : uninstall_cli_link(/*force=*/false, /*allow_gui_auth=*/true);

                 auto ma = macos_app_json();
                 if (r.ok) {
                     json out{{"ok", true}, {"message", r.message}};
                     if (ma) out["macos_app"] = std::move(*ma);
                     res.set_content(out.dump(), "application/json");
                     return;
                 }
                 if (r.cancelled) {
                     json out{{"ok", false}, {"cancelled", true}, {"message", r.message}};
                     if (ma) out["macos_app"] = std::move(*ma);
                     res.set_content(out.dump(), "application/json");
                     return;
                 }
                 const int status = (r.code == "conflict" || r.code == "temporary_location" ||
                                     r.code == "not_in_applications") ? 409 : 500;
                 send_error(res, status, r.code.empty() ? "cli_link_failed" : r.code, r.message);
#endif
             });

    svr.Get(p + "/api/jobs", [&jobs](const httplib::Request&, httplib::Response& res) {
        json arr = json::array();  // JobManager::list() is newest-first
        for (const auto& s : jobs.list())
            arr.push_back(json{{"job_id", s.id},
                               {"status", status_str(s.status)},
                               {"created", static_cast<std::int64_t>(s.created)},
                               {"file_count", s.file_count}});
        res.set_content(arr.dump(), "application/json");
    });

    svr.Post(p + "/api/jobs", [&jobs, features](const httplib::Request& req,
                                                httplib::Response& res) {
        if (!req.is_multipart_form_data()) {
            send_error(res, 415, "invalid_content_type",
                       "POST /api/jobs requires multipart/form-data");
            return;
        }

        // Per-file cap, enforced over the parsed multipart parts (naming the
        // offenders) before any sniffing or persistence. get_files returns
        // the parts BY VALUE (its own copy), so parts is non-const and the
        // bytes are MOVED into the PendingUpload below (peak ~= request +
        // this vector, per the spec's 2x budget).
        auto parts = req.form.get_files("files");  // send order
        std::string oversize;
        for (const auto& part : parts) {
            if (part.content.size() <= kMaxFileBytes) continue;
            if (!oversize.empty()) oversize += ", ";
            oversize += part.filename.empty() ? "(unnamed part)" : part.filename;
        }
        if (!oversize.empty()) {
            send_error(res, 413, "payload_too_large",
                       "file(s) exceed the 200 MiB per-file cap: " + oversize);
            return;
        }

        JobOptions opts;
        if (req.form.has_field("options")) {
            // A browser FormData string part carries no filename, so v0.56's
            // reader files it under fields, not files.
            std::string code, msg;
            if (!validate_options_part(req.form.get_field("options"), features, opts,
                                       code, msg)) {
                send_error(res, 400, code, msg);
                return;
            }
        }

        // Sniff each upload: rejects become terminal per-file failed rows via
        // create_job (one bad file never sinks the POST).
        std::vector<PendingUpload> files;
        std::vector<std::pair<std::string, std::string>> failed;
        int part_i = 0;
        for (auto& part : parts) {  // non-const: part.content is moved from below
            const std::string name =
                part.filename.empty() ? "image" + std::to_string(part_i) : part.filename;
            ++part_i;
            const SniffResult s = sniff_image(
                reinterpret_cast<const unsigned char*>(part.content.data()),
                part.content.size());
            if (s.too_large) {
                failed.emplace_back(
                    name, "image too large (" + std::to_string(s.width) + "x"
                              + std::to_string(s.height) + ")");
                continue;
            }
            if (s.empty) {                             // the sniff's own 0-byte flag: one source
                failed.emplace_back(name, "empty file: " + name);
                continue;
            }
            if (s.format == SniffFormat::Unsupported) {
                failed.emplace_back(name,
                                    "unsupported format: " + name + " (use PNG, JPEG, or WebP)");
                continue;
            }
            files.push_back(PendingUpload{name, s.ext, std::move(part.content)});
        }
        if (files.empty()) {
            send_error(res, 400, "no_supported_images", "no supported images");
            return;
        }

        std::string job_id;
        const auto err = jobs.create_job(files, failed, opts, kJobMaxFiles, kJobMaxBytes,
                                         job_id);
        if (err) {
            if (*err == "too_many_pending")
                send_error(res, 429, "too_many_pending",
                           "too many pending jobs; wait for one to finish");
            else if (*err == "payload_too_large")
                send_error(res, 413, "payload_too_large",
                           "job exceeds the 100-file / 1 GiB per-job cap or the 4 GB "
                           "storage bound");
            else  // "storage_error"
                send_error(res, 500, "storage_error", "could not persist the upload");
            return;
        }
        res.set_content(json{{"job_id", job_id}}.dump(), "application/json");
    });

    svr.Get(p + "/api/jobs/(\\w+)",
            [&jobs](const httplib::Request& req, httplib::Response& res) {
                auto snap = jobs.get(req.matches[1].str());
                if (!snap) {
                    send_error(res, 404, "unknown_job", "unknown job id");
                    return;
                }
                res.set_content(snapshot_json(*snap).dump(), "application/json");
            });

    svr.Post(p + "/api/jobs/(\\w+)/cancel",
             [&jobs](const httplib::Request& req, httplib::Response& res) {
                 const std::string id = req.matches[1].str();
                 std::optional<JobStatus> current;
                 std::string code;
                 if (jobs.cancel(id, current, code)) {
                     auto snap = jobs.get(id);  // fresh state post-cancel
                     if (snap) {
                         res.set_content(snapshot_json(*snap).dump(), "application/json");
                         return;
                     }
                     res.set_content(json{{"job_id", id}}.dump(), "application/json");
                     return;
                 }
                 if (code == "unknown_job") {
                     send_error(res, 404, "unknown_job", "unknown job id");
                     return;
                 }
                 // "job_already_finished": 409 with the current state.
                 send_error(res, 409, "job_already_finished",
                            std::string("job already finished (status: ")
                                + (current ? status_str(*current) : "unknown") + ")");
             });

    // The page's Quit button: answer first, then run the Ctrl-C-equivalent
    // graceful path (the callback stops the accept loop; the run-loop caller
    // owns the bounded cancel/join + session-dir cleanup tail). The response
    // is written on this request's own connection, which stop() does not
    // touch (it only closes the listen socket).
    svr.Post(p + "/api/shutdown",
             [request_shutdown](const httplib::Request&, httplib::Response& res) {
                 if (!request_shutdown) {
                     send_error(res, 503, "shutdown_unavailable",
                                "this server was not started with a shutdown hook");
                     return;
                 }
                 res.set_content(R"({"stopping":true})", "application/json");
                 request_shutdown();
             });

    svr.Get(p + "/api/jobs/(\\w+)/download.zip",
            [&jobs](const httplib::Request& req, httplib::Response& res) {
                const std::string id = req.matches[1].str();
                auto snap = jobs.get(id);
                if (!snap) {
                    send_error(res, 404, "unknown_job", "unknown job id");
                    return;
                }

                std::vector<ZipEntry> entries;
                entries.reserve(snap->files.size());
                std::unordered_set<std::string> used_names;
                for (const auto& f : snap->files) {
                    if (f.outcome != FileOutcome::Removed || !f.has_clean) continue;
                    auto path = jobs.file_artifact(id, f.index, /*cleaned=*/true);
                    if (!path) continue;
                    std::string data;
                    if (!read_file_bytes(*path, data)) continue;
                    std::string name = download_name(*snap, f, /*cleaned=*/true);
                    // Defensive: sanitize_filename already strips path separators,
                    // and orig_ext is server-sniffed, so entry names never carry paths.
                    for (char& ch : name)
                        if (ch == '/' || ch == '\\') ch = '_';
                    if (!used_names.insert(name).second) {
                        const std::string suffix = "_clean." + f.orig_ext;
                        const std::string base =
                            (name.size() > suffix.size() &&
                             name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
                                ? name.substr(0, name.size() - suffix.size())
                                : stem_of(name);
                        for (int n = 2; ; ++n) {
                            std::string cand = base + "_" + std::to_string(n) + suffix;
                            if (used_names.insert(cand).second) {
                                name = std::move(cand);
                                break;
                            }
                        }
                    }
                    entries.push_back(ZipEntry{std::move(name), std::move(data)});
                }

                if (entries.empty()) {
                    send_error(res, 404, "no_cleaned_files",
                               "no cleaned files available in this job");
                    return;
                }

                auto zip_bytes = build_store_zip(entries);
                if (!zip_bytes) {
                    send_error(res, 500, "archive_too_large",
                               "archive exceeds 32-bit ZIP size limit");
                    return;
                }

                res.set_content(std::move(*zip_bytes), "application/zip");
                res.set_header("Content-Disposition",
                               "attachment; filename=\"wmr-" + id + "-cleaned.zip\"");
            });

    svr.Get(p + "/api/jobs/(\\w+)/files/(\\d+)/image",
            [&jobs](const httplib::Request& req, httplib::Response& res) {
                const std::string id = req.matches[1].str();
                // {i}: from_chars only (never stoi); the route regex already
                // guarantees digits, so this only rejects int overflow.
                const std::string digits = req.matches[2].str();
                int index = 0;
                const auto parsed = std::from_chars(
                    digits.data(), digits.data() + digits.size(), index);
                if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size()) {
                    send_error(res, 404, "unknown_file", "no such file in this job");
                    return;
                }

                const std::string kind = req.get_param_value("kind");
                const bool cleaned = kind.empty() || kind == "cleaned";
                if (!cleaned && kind != "original") {
                    send_error(res, 400, "invalid_option", "kind must be cleaned or original");
                    return;
                }

                auto snap = jobs.get(id);
                if (!snap) {
                    send_error(res, 404, "unknown_job", "unknown job id");
                    return;
                }
                const GuiFile* f = nullptr;
                for (const auto& cand : snap->files)
                    if (cand.index == index) {
                        f = &cand;
                        break;
                    }
                // Paths resolve ONLY through the in-memory map: unknown
                // job/index, pending, no-watermark, or a missing orig all 404.
                auto path = jobs.file_artifact(id, index, cleaned);
                if (!f || !path) {
                    send_error(res, 404, "unknown_file", "no such file in this job");
                    return;
                }

                // Streams from disk (mmap content provider; a vanished file
                // turns into a plain 404 inside httplib).
                res.set_file_content(path->string(), mime_for(f->orig_ext));
                res.set_header("Content-Disposition",
                               "attachment; filename*=UTF-8''"
                                   + pct_encode(download_name(*snap, *f, cleaned)));
            });
}

}  // namespace wmr::gui
