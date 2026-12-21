// GUI live-server integration tests (Task 8): boot the REAL GuiServer +
// JobManager stack on an ephemeral port inside the test process and drive it
// over loopback HTTP with cpp-httplib's client. Everything is synthesized in
// memory (no test-images/ fixtures). Covers the security gates (AC3), the
// upload/queue caps (AC4), the job lifecycle (upload -> poll -> download,
// cancel queued/running, list ordering, error codes), and the CLI-policy
// parity invariant (AC7: the downloaded cleaned bytes must equal an
// in-process remove_still + write_still_output run on the same fixture).
//
// Blocking cases inject a processor pinned on a promise (the gui_jobs_test
// pattern). The ReleaseOnExit guard MUST be declared AFTER the ServerCtx so
// it is destroyed (and releases) BEFORE the manager joins its worker: a
// worker still blocked at join time rides the 5 s bounded stop into
// std::_Exit(0) and kills the whole test binary.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "gui/vendored.hpp"  // httplib + nlohmann::json (single include point)

#include "core/blend_modes.hpp"
#include "core/still_remove.hpp"
#include "core/watermark_engine.hpp"
#include "detection/still_geometry.hpp"  // kStillPresetNames
#include "gui/api.hpp"
#include "gui/embedded_ui.hpp"
#include "gui/http_server.hpp"
#include "gui/jobs.hpp"
#include "gui/options.hpp"

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

using namespace wmr;
using namespace wmr::gui;
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

// --- fixture helpers (the gui_jobs_test shapes) ---

// RAII temp dir (unique name: pid + counter + steady-clock ns).
struct TempDir {
    fs::path p;
    TempDir() {
        static std::atomic<unsigned> counter{0};
        const auto ns = std::chrono::steady_clock::now().time_since_epoch().count();
        p = fs::temp_directory_path() / ("wmr_gui_srv_" + std::to_string(getpid()) + "_" +
                                         std::to_string(counter.fetch_add(1)) + "_" +
                                         std::to_string(ns));
        fs::create_directories(p);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(p, ec);
    }
};

// Fires a blocking processor's release promise when the test scope exits, even
// on assertion failure (see the file-top comment for the declaration order).
struct ReleaseOnExit {
    std::promise<void>& p;
    ~ReleaseOnExit() {
        try {
            p.set_value();
        } catch (...) {
        }
    }
};

std::string encode_png(const cv::Mat& img) {
    std::vector<unsigned char> buf;
    cv::imencode(".png", img, buf);
    return std::string(buf.begin(), buf.end());
}

std::string small_png_bytes() {  // valid, sniffable, tiny (queue-cap posts)
    return encode_png(cv::Mat(30, 30, CV_8UC3, cv::Scalar(90, 90, 90)));
}

// The canonical detectable fixture (still_remove_test recipe): a V1 mark
// added by the engine at the model position on gray content.
cv::Mat marked_mat() {
    cv::Mat img(500, 500, CV_8UC3, cv::Scalar(90, 90, 90));
    WatermarkEngine engine;
    engine.add_watermark(img);
    return img;
}

// Busy synthetic content with no watermark (still_remove_test recipe): the
// detectors must report no-watermark.
cv::Mat busy_mat() {
    cv::Mat img(500, 500, CV_8UC3);
    for (int y = 0; y < img.rows; ++y)
        for (int x = 0; x < img.cols; ++x)
            img.at<cv::Vec3b>(y, x) = {(uchar)((x * 7) % 251), (uchar)((y * 13) % 241),
                                       (uchar)((x * y) % 233)};
    return img;
}

std::string read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string to_lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// --- HTTP helpers: a fresh client per call (no stale keep-alive edge cases) ---

httplib::Result http_get(int port, const std::string& path,
                         const httplib::Headers& headers = {}) {
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(5);
    cli.set_read_timeout(20);
    return cli.Get(path, headers);
}

httplib::Result http_post(int port, const std::string& path) {
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(5);
    cli.set_read_timeout(20);
    return cli.Post(path);
}

// POST /api/jobs with the given (filename, bytes) file parts. The "options"
// part's filename MUST be the empty string: a part is a FIELD iff its filename
// is empty, so the server's form.get_field("options") sees it.
httplib::Result http_post_job(
    int port, const std::string& token,
    const std::vector<std::pair<std::string, std::string>>& files,
    const std::string& options_json = R"({"denoise":"off"})") {
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(5);
    cli.set_read_timeout(20);
    cli.set_write_timeout(20);
    httplib::UploadFormDataItems items;
    for (const auto& f : files)
        items.push_back({"files", f.second, f.first, "image/png"});
    if (!options_json.empty())
        items.push_back({"options", options_json, "", "application/json"});
    return cli.Post("/" + token + "/api/jobs", items);
}

// Bounded poll until the job reaches a terminal status; returns the final
// snapshot JSON (the detail endpoint's shape).
json wait_job_terminal(int port, const std::string& token, const std::string& id,
                       int timeout_ms = 10000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    for (;;) {
        auto res = http_get(port, "/" + token + "/api/jobs/" + id);
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        const auto j = json::parse(res->body);
        const std::string status = j["status"];
        if (status == "done" || status == "failed" || status == "cancelled") return j;
        REQUIRE(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// Bounded poll until every listed id is terminal via the list endpoint;
// returns the full list array (newest first).
json wait_list_all_terminal(int port, const std::string& token,
                            const std::vector<std::string>& ids, int timeout_ms = 15000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    for (;;) {
        auto res = http_get(port, "/" + token + "/api/jobs");
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        const auto arr = json::parse(res->body);
        bool all = true;
        for (const auto& id : ids) {
            bool terminal = false;
            for (const auto& e : arr)
                if (e["job_id"] == id) {
                    const std::string s = e["status"];
                    terminal = s == "done" || s == "failed" || s == "cancelled";
                }
            if (!terminal) all = false;
        }
        if (all) return arr;
        REQUIRE(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// Boots the real stack in-thread: JobManager over a temp run dir + GuiServer
// on its own thread (ephemeral port, no browser). The token is captured in
// the route registrar (which runs inside run(), before the bind), so the main
// thread never guesses it; readiness is then a bounded HTTP poll.
class ServerCtx {
public:
    ServerCtx() {
        mgr_ = std::make_unique<JobManager>(tmp_.p / "run");
        srv_thread_ = std::thread([this] {
            run_rc_ = server_.run(
                GuiServerConfig{0, false, ""},
                [this](httplib::Server& svr, const std::string& t) {
                    token_ = t;
                    register_routes(svr, t, *mgr_, build_api_features(), EmbeddedUi{},
                                    [this] { shutdown_called_.store(true); server_.stop(); });
                    token_ready_.store(true);  // release: publishes the token_ write
                });
            srv_done_.store(true);
        });
        if (!wait_ready()) {
            // Teardown BEFORE throwing: a joinable thread member terminating
            // mid-constructor would kill the binary.
            server_.stop();
            if (srv_thread_.joinable()) srv_thread_.join();
            throw std::runtime_error("gui server did not become ready within 10 s");
        }
    }

    ~ServerCtx() { shutdown(); }

    ServerCtx(const ServerCtx&) = delete;
    ServerCtx& operator=(const ServerCtx&) = delete;

    // Idempotent: stop the accept loop, join the server thread. The manager
    // then joins its worker as a member; any blocking processor must already
    // be released (the ReleaseOnExit discipline).
    void shutdown() {
        if (shut_) return;
        shut_ = true;
        server_.stop();
        if (srv_thread_.joinable()) srv_thread_.join();
    }

    JobManager& manager() { return *mgr_; }
    int port() const { return port_; }
    const std::string& token() const { return token_; }
    int run_rc() const { return run_rc_; }
    bool shutdown_called() const { return shutdown_called_.load(); }
    bool srv_done() const { return srv_done_.load(); }

private:
    bool wait_ready() {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!token_ready_.load()) {
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        // bound_port() turns positive between the registrar and listen (the
        // readiness poll below is the real synchronization point).
        while (server_.bound_port() <= 0) {
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        port_ = server_.bound_port();
        for (;;) {  // the bind is done; the accept loop may not be yet
            auto res = http_get(port_, "/" + token_ + "/api/version");
            if (res && res->status == 200) return true;
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    TempDir tmp_;
    std::unique_ptr<JobManager> mgr_;  // joined by its own dtor, after the server thread is down
    GuiServer server_;
    std::thread srv_thread_;
    std::string token_;                // written by the server thread, published via token_ready_
    std::atomic<bool> token_ready_{false};
    std::atomic<bool> shutdown_called_{false};
    std::atomic<bool> srv_done_{false};
    int port_ = 0;
    int run_rc_ = -1;
    bool shut_ = false;
};

#ifndef _WIN32
// A raw loopback socket for the two cases the client API cannot express: the
// httplib client always sends a Host header and a truthful Content-Length.
// Non-blocking writes + poll, and writes never raise SIGPIPE (SO_NOSIGPIPE on
// macOS, MSG_NOSIGNAL elsewhere), so an early server response cannot be lost
// to a blocked or reset send.
class RawConn {
public:
    explicit RawConn(int port) {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        REQUIRE(fd_ >= 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<unsigned short>(port));
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
#ifdef SO_NOSIGPIPE
        int one = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
        const int flags = ::fcntl(fd_, F_GETFL, 0);
        REQUIRE(flags >= 0);
        REQUIRE(::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) == 0);
    }
    ~RawConn() {
        if (fd_ >= 0) ::close(fd_);
    }
    RawConn(const RawConn&) = delete;
    RawConn& operator=(const RawConn&) = delete;

    bool send_all(const char* data, std::size_t n) {
        std::size_t off = 0;
        while (off < n) {
            const ssize_t w = ::send(fd_, data + off, n - off, send_flags());
            if (w > 0) {
                off += static_cast<std::size_t>(w);
                continue;
            }
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                pollfd p{fd_, POLLOUT, 0};
                if (::poll(&p, 1, 5000) <= 0) return false;
                continue;
            }
            return false;  // hung up
        }
        return true;
    }

    // Stream `chunk` until `total` bytes are sent or the server responds /
    // hangs up (checked between writes via poll, never by blocking in send);
    // then read the response.
    std::string flood_then_read(const std::string& chunk, long long sent, long long total,
                                int timeout_s) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);
        while (sent < total) {
            pollfd p{fd_, POLLIN | POLLOUT, 0};
            const int r = ::poll(&p, 1, 200);
            if (r < 0) break;
            if (r > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                break;  // the response (or hangup) is here: stop writing NOW
            if (r > 0 && (p.revents & POLLOUT) != 0) {
                const ssize_t w = ::send(fd_, chunk.data(), chunk.size(), send_flags());
                if (w > 0) sent += w;
                else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                    break;  // hung up mid-flood: fall through to the read
            }
            if (std::chrono::steady_clock::now() > deadline) break;
        }
        return read_all(5000);
    }

    // Read to EOF (our raw requests always send "Connection: close") under a
    // deadline.
    std::string read_all(int timeout_ms) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeout_ms);
        std::string out;
        char buf[16384];
        for (;;) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       deadline - std::chrono::steady_clock::now())
                                       .count();
            if (remaining <= 0) break;
            pollfd p{fd_, POLLIN, 0};
            if (::poll(&p, 1, static_cast<int>(remaining)) <= 0) break;
            const ssize_t n = ::recv(fd_, buf, sizeof buf, 0);
            if (n > 0) out.append(buf, static_cast<std::size_t>(n));
            else if (n == 0 || errno != EAGAIN)
                break;  // EOF or error: the response is complete
        }
        return out;
    }

private:
    static int send_flags() {
#ifdef MSG_NOSIGNAL
        return MSG_NOSIGNAL;
#else
        return 0;
#endif
    }

    int fd_ = -1;
};
#endif  // !_WIN32

// No response may ever carry a CORS-unlock header (AC3).
void check_no_cors(const httplib::Response& r) {
    for (const auto& kv : r.headers)
        CHECK(to_lower(kv.first).rfind("access-control-allow-", 0) != 0);
}

std::uint16_t read_le16(const std::string& s, std::size_t off) {
    return static_cast<std::uint16_t>(
        static_cast<unsigned char>(s[off]) |
        (static_cast<unsigned char>(s[off + 1]) << 8));
}

std::uint32_t read_le32(const std::string& s, std::size_t off) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[off])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 3])) << 24);
}

std::uint32_t test_crc32(const std::string& data) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i)
            crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
    }
    return crc ^ 0xFFFFFFFFu;
}

}  // namespace

TEST_CASE("boots on an ephemeral port and tears down cleanly", "[gui][gui-server]") {
    ServerCtx ctx;
    REQUIRE(ctx.port() > 0);
    REQUIRE(ctx.token().size() == 32);  // 32 lowercase hex chars

    auto res = http_get(ctx.port(), "/" + ctx.token() + "/api/version");
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const auto j = json::parse(res->body);
    REQUIRE(j.contains("version"));
    REQUIRE(j.contains("features"));
    REQUIRE(j.contains("presets"));

    ctx.shutdown();
    REQUIRE(ctx.run_rc() == 0);  // a clean stop, not a bind failure
}

TEST_CASE("version endpoint lists the calibrated presets and build features", "[gui][gui-server]") {
    ServerCtx ctx;
    auto res = http_get(ctx.port(), "/" + ctx.token() + "/api/version");
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const auto j = json::parse(res->body);
    REQUIRE(j["presets"].size() == std::size(kStillPresetNames));
    for (std::size_t i = 0; i < std::size(kStillPresetNames); ++i)
        REQUIRE(j["presets"][i].get<std::string>() == kStillPresetNames[i]);
    REQUIRE(j["features"]["denoise_ai"].get<bool>() == build_api_features().denoise_ai);
    // The update field appears only when run_gui started the background
    // update check; the fixture never does, so tests touch no network.
    REQUIRE_FALSE(j.contains("update"));
}

TEST_CASE("security gates: un-prefixed paths, bad tokens, hostile Host, cross-site fetches",
          "[gui][gui-server]") {
    ServerCtx ctx;
    const std::string base = "/" + ctx.token();

    // Un-prefixed UI paths: 404 with an EMPTY body (probes learn nothing).
    for (const char* path : {"/", "/favicon.ico"}) {
        auto res = http_get(ctx.port(), path);
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 404);
        REQUIRE(res->body.empty());
        check_no_cors(*res);
    }

    // A well-formed but WRONG token: indistinguishable 404.
    std::string bad_token = ctx.token();
    bad_token.back() = bad_token.back() == '0' ? '1' : '0';
    {
        auto res = http_get(ctx.port(), "/" + bad_token + "/api/version");
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 404);
        check_no_cors(*res);
    }

    // DNS-rebinding defense: a foreign Host is rejected even with the right
    // token (the connection is loopback but the header declares evil.com).
    {
        auto res = http_get(ctx.port(), base + "/api/version",
                            httplib::Headers{{"Host", "evil.com:" + std::to_string(ctx.port())}});
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 404);
        check_no_cors(*res);
    }

    // Cross-site fetches are refused with 403 (everything above is 404).
    {
        auto res = http_get(ctx.port(), base + "/api/version",
                            httplib::Headers{{"Sec-Fetch-Site", "cross-site"}});
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 403);
        check_no_cors(*res);
    }

#ifndef _WIN32
    // A Host-less request (raw bytes; the client API always sends one).
    {
        RawConn conn(ctx.port());
        const std::string req =
            "GET " + base + "/api/version HTTP/1.1\r\nConnection: close\r\n\r\n";
        REQUIRE(conn.send_all(req.data(), req.size()));
        const std::string resp = conn.read_all(5000);
        REQUIRE(resp.rfind("HTTP/1.1 404", 0) == 0);
        REQUIRE(to_lower(resp).find("access-control-allow-") == std::string::npos);
    }
#endif

    // The gates do not over-block: valid token + default Host serves the
    // version and the real embedded UI page.
    {
        auto res = http_get(ctx.port(), base + "/api/version");
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        check_no_cors(*res);
    }
    {
        auto res = http_get(ctx.port(), base + "/");
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        REQUIRE(!res->body.empty());  // the embedded UI actually serves
        check_no_cors(*res);
    }
}

#ifndef _WIN32
TEST_CASE("a request body past the 1 GiB cap is refused 413", "[gui][gui-server]") {
    ServerCtx ctx;
    // The cap trips on RECEIVED bytes (the server streams the multipart body
    // and errors once the running total crosses 1 GiB), so the client must
    // actually stream past the cap; it stops the moment the 413 arrives. The
    // server buffers just over 1 GiB of the one part before tripping.
    RawConn conn(ctx.port());
    const std::string boundary = "wmr-test-boundary";
    const long long declared = (1ll << 30) + 4096;
    const std::string head =
        "POST /" + ctx.token() + "/api/jobs HTTP/1.1\r\n"
        "Host: 127.0.0.1:" + std::to_string(ctx.port()) + "\r\n"
        "Content-Type: multipart/form-data; boundary=" + boundary + "\r\n"
        "Content-Length: " + std::to_string(declared) + "\r\n"
        "Connection: close\r\n"
        "\r\n"
        "--" + boundary + "\r\n"
        "Content-Disposition: form-data; name=\"files\"; filename=\"big.png\"\r\n"
        "Content-Type: application/octet-stream\r\n"
        "\r\n";
    REQUIRE(conn.send_all(head.data(), head.size()));
    const std::string chunk(256 * 1024, 'x');
    const std::string resp =
        conn.flood_then_read(chunk, static_cast<long long>(head.size()), declared, 60);
    REQUIRE(!resp.empty());
    REQUIRE(resp.rfind("HTTP/1.1 413", 0) == 0);
}

TEST_CASE("a declared Content-Length past the cap is refused 413 before the body",
          "[gui][gui-server]") {
    ServerCtx ctx;
    // Honest-client fast path (the flood case above is the hard bound): the
    // DECLARED length alone triggers the 413 from the pre-routing handler, so
    // the exchange sends ~200 bytes total and the response must come back
    // essentially immediately (no body streaming, no drain wait).
    RawConn conn(ctx.port());
    const std::string req =
        "POST /" + ctx.token() + "/api/jobs HTTP/1.1\r\n"
        "Host: 127.0.0.1:" + std::to_string(ctx.port()) + "\r\n"
        "Content-Type: multipart/form-data; boundary=x\r\n"
        "Content-Length: 2147483648\r\n"  // 2 GiB, past the 1 GiB cap
        "Connection: close\r\n"
        "\r\n"
        "abcd";
    const auto t0 = std::chrono::steady_clock::now();
    REQUIRE(conn.send_all(req.data(), req.size()));
    const std::string resp = conn.read_all(5000);
    const auto elapsed = std::chrono::steady_clock::now() - t0;
    REQUIRE(!resp.empty());
    REQUIRE(resp.rfind("HTTP/1.1 413", 0) == 0);
    REQUIRE(resp.find("\"payload_too_large\"") != std::string::npos);
    REQUIRE(resp.find("request body exceeds the 1 GiB cap") != std::string::npos);
    REQUIRE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() < 2000);
}
#endif  // !_WIN32

TEST_CASE("a ninth pending job is refused 429 too_many_pending", "[gui][gui-server]") {
    std::promise<void> release;
    const auto go = release.get_future().share();
    ServerCtx ctx;  // the blocking processor is injected below, BEFORE the first POST
    ctx.manager().set_processor_for_tests([go](GuiFile& f, const JobOptions&, const fs::path&) {
        go.wait();  // every call blocks: 1 running + 7 queued = 8 outstanding
        f.outcome = FileOutcome::Removed;
        f.has_clean = true;
        return f;
    });
    ReleaseOnExit on_fail{release};  // AFTER ctx: releases before the manager joins

    const std::string png = small_png_bytes();
    std::vector<std::string> ids;
    for (int i = 0; i < 8; ++i) {
        INFO("create job " << i);
        auto res = http_post_job(ctx.port(), ctx.token(), {{"a.png", png}});
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        ids.push_back(json::parse(res->body)["job_id"].get<std::string>());
    }

    // 8 outstanding: the 9th is refused before it is queued.
    auto res = http_post_job(ctx.port(), ctx.token(), {{"a.png", png}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 429);
    REQUIRE(json::parse(res->body)["error"]["code"].get<std::string>() == "too_many_pending");

    release.set_value();
    const auto arr = wait_list_all_terminal(ctx.port(), ctx.token(), ids);
    REQUIRE(arr.size() == 8);  // the refused POST never became a job
}

TEST_CASE("happy path: upload a marked image, poll to done, download the cleaned file",
          "[gui][gui-server]") {
    ServerCtx ctx;  // the real engine processor (no injection)
    auto res = http_post_job(ctx.port(), ctx.token(), {{"marked.png", encode_png(marked_mat())}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();

    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "done");
    REQUIRE(job["files"].size() == 1);
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");
    // has_orig gates the UI's forced-row size synthesis (and kind=original);
    // its absence once made that synthesis dead code.
    REQUIRE(job["files"][0]["has_orig"].get<bool>() == true);

    auto dl = http_get(ctx.port(),
                       "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    REQUIRE(dl != nullptr);
    REQUIRE(dl->status == 200);
    // Download contract (spec "Storage naming"): the RFC 5987 filename* form
    // with the pct-encoded <stem>_clean.<ext> download name. "marked.png"
    // is all unreserved chars, so pct_encode passes it through unchanged.
    const std::string disp = dl->get_header_value("Content-Disposition");
    const std::string prefix = "attachment; filename*=UTF-8''";
    REQUIRE(disp.rfind(prefix, 0) == 0);
    REQUIRE(disp.substr(prefix.size()) == "marked_clean.png");
    const cv::Mat img = cv::imdecode(
        cv::Mat(1, (int)dl->body.size(), CV_8UC1, (void*)dl->body.data()), cv::IMREAD_COLOR);
    REQUIRE(!img.empty());
    REQUIRE(img.cols == 500);
    REQUIRE(img.rows == 500);
}

TEST_CASE("two uploads with the same client filename both download, second suffixed _2",
          "[gui][gui-server]") {
    ServerCtx ctx;  // the real engine processor (no injection)
    const std::string png = encode_png(marked_mat());
    auto res = http_post_job(ctx.port(), ctx.token(),
                             {{"marked.png", png}, {"marked.png", png}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();

    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "done");
    REQUIRE(job["files"].size() == 2);
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");
    REQUIRE(job["files"][1]["outcome"].get<std::string>() == "removed");

    // Collision naming (spec "Storage naming"): the FIRST file keeps the plain
    // download name; every later same-stem file gets _2/_3/... BEFORE the
    // _clean suffix (stem_2_clean.png, not stem_clean_2.png).
    const std::string prefix = "attachment; filename*=UTF-8''";
    auto dl0 = http_get(ctx.port(),
                        "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    REQUIRE(dl0 != nullptr);
    REQUIRE(dl0->status == 200);
    const std::string disp0 = dl0->get_header_value("Content-Disposition");
    REQUIRE(disp0.rfind(prefix, 0) == 0);
    REQUIRE(disp0.substr(prefix.size()) == "marked_clean.png");

    auto dl1 = http_get(ctx.port(),
                        "/" + ctx.token() + "/api/jobs/" + id + "/files/1/image?kind=cleaned");
    REQUIRE(dl1 != nullptr);
    REQUIRE(dl1->status == 200);
    const std::string disp1 = dl1->get_header_value("Content-Disposition");
    REQUIRE(disp1.rfind(prefix, 0) == 0);
    REQUIRE(disp1.substr(prefix.size()) == "marked_2_clean.png");
}

TEST_CASE("downloaded cleaned bytes equal the in-process still-remove output",
          "[gui][gui-server]") {
    ServerCtx ctx;
    TempDir scratch;
    const std::string png = encode_png(marked_mat());

    auto res = http_post_job(ctx.port(), ctx.token(), {{"marked.png", png}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();
    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");

    auto dl = http_get(ctx.port(),
                       "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    REQUIRE(dl != nullptr);
    REQUIRE(dl->status == 200);

    // The reference run mirrors JobManager::process_file exactly: decode the
    // SAME uploaded bytes, the CLI-verbatim StillRemoveOptions (denoise off),
    // then the shared write tail (PNG, provenance strip).
    cv::Mat img = cv::imdecode(cv::Mat(1, (int)png.size(), CV_8UC1, (void*)png.data()),
                               cv::IMREAD_COLOR);
    WatermarkEngine engine;
    StillRemoveOptions sro;
    const StillRemoveOutcome r = remove_still(engine, img, sro);
    REQUIRE(r.outcome == StillOutcome::Removed);
    const fs::path ref_path = scratch.p / "ref.png";
    REQUIRE(write_still_output(ref_path, img, /*keep_provenance=*/false));
    REQUIRE(dl->body == read_file_bytes(ref_path));
}

TEST_CASE("no-watermark outcome and a sniff-rejected upload row", "[gui][gui-server]") {
    ServerCtx ctx;
    auto res = http_post_job(ctx.port(), ctx.token(),
                             {{"clean.png", encode_png(busy_mat())},
                              {"notes.txt", "this is not an image at all"}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);  // one bad file never sinks the POST
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();

    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "done");
    REQUIRE(job["files"].size() == 2);
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "no-watermark");
    REQUIRE(job["files"][1]["outcome"].get<std::string>() == "failed");
    REQUIRE(job["files"][1]["error"].get<std::string>().find("unsupported") !=
            std::string::npos);

    // No cleaned artifact exists for a no-watermark file...
    auto cleaned = http_get(
        ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    REQUIRE(cleaned != nullptr);
    REQUIRE(cleaned->status == 404);
    // ...and no original either for the sniff-rejected row (nothing persisted).
    auto orig = http_get(
        ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/files/1/image?kind=original");
    REQUIRE(orig != nullptr);
    REQUIRE(orig->status == 404);
}

TEST_CASE("cancel a queued job: immediate cancel, files never run", "[gui][gui-server]") {
    std::promise<void> first_entered;
    std::promise<void> release;
    const auto go = release.get_future().share();
    // BEFORE ctx: the processor below captures it by reference, and on a
    // REQUIRE-failure unwind it must die after the manager joins its worker
    // (ctx's destructor), not before.
    std::atomic<int> calls{0};
    ServerCtx ctx;
    ctx.manager().set_processor_for_tests(
        [&first_entered, &calls, go](GuiFile& f, const JobOptions&, const fs::path&) {
            if (calls.fetch_add(1) == 0) {  // block only inside job 1's single file
                first_entered.set_value();
                go.wait();
            }
            f.outcome = FileOutcome::Removed;
            f.has_clean = true;
            return f;
        });
    ReleaseOnExit on_fail{release};

    const std::string png = small_png_bytes();
    auto r1 = http_post_job(ctx.port(), ctx.token(), {{"a.png", png}});
    REQUIRE(r1 != nullptr);
    REQUIRE(r1->status == 200);
    const std::string id1 = json::parse(r1->body)["job_id"].get<std::string>();
    // Bounded: a plain .wait() would hang the whole binary if the worker
    // never entered the processor.
    REQUIRE(first_entered.get_future().wait_for(std::chrono::seconds(10)) ==
            std::future_status::ready);  // the worker is inside job 1's file

    auto r2 = http_post_job(ctx.port(), ctx.token(), {{"b.png", png}});
    REQUIRE(r2 != nullptr);
    REQUIRE(r2->status == 200);
    const std::string id2 = json::parse(r2->body)["job_id"].get<std::string>();

    auto cancel = http_post(ctx.port(), "/" + ctx.token() + "/api/jobs/" + id2 + "/cancel");
    REQUIRE(cancel != nullptr);
    REQUIRE(cancel->status == 200);
    const auto cancelled = json::parse(cancel->body);
    REQUIRE(cancelled["status"].get<std::string>() == "cancelled");  // immediate
    REQUIRE(cancelled["files"][0]["outcome"].get<std::string>() == "not-run");

    release.set_value();
    REQUIRE(wait_job_terminal(ctx.port(), ctx.token(), id1)["status"].get<std::string>() ==
            "done");
    // The cancelled job never ran, even after the worker drained the queue.
    auto after = http_get(ctx.port(), "/" + ctx.token() + "/api/jobs/" + id2);
    REQUIRE(after != nullptr);
    const auto j2 = json::parse(after->body);
    REQUIRE(j2["status"].get<std::string>() == "cancelled");
    REQUIRE(j2["files"][0]["outcome"].get<std::string>() == "not-run");
}

TEST_CASE("cancel a running job: completed file kept and downloadable", "[gui][gui-server]") {
    std::promise<void> f0_in;
    std::promise<void> release;
    const auto go = release.get_future().share();
    ServerCtx ctx;
    const std::string tiny = encode_png(cv::Mat(4, 4, CV_8UC3, cv::Scalar(7, 8, 9)));
    ctx.manager().set_processor_for_tests(
        [&f0_in, go, tiny](GuiFile& f, const JobOptions&, const fs::path& job_dir) {
            f.outcome = FileOutcome::Removed;
            f.has_clean = true;
            // A real artifact on disk: the download route streams from the path.
            std::error_code ec;
            fs::create_directories(job_dir / "out", ec);
            {
                std::ofstream out(job_dir / "out" /
                                      (std::to_string(f.index) + "_clean." + f.orig_ext),
                                  std::ios::binary);
                out << tiny;
            }
            if (f.index == 0) {
                f0_in.set_value();
                go.wait();  // the cancel lands while file 0 is mid-flight
            }
            return f;
        });
    ReleaseOnExit on_fail{release};

    auto res = http_post_job(ctx.port(), ctx.token(),
                             {{"a.png", small_png_bytes()}, {"b.png", small_png_bytes()}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();
    REQUIRE(f0_in.get_future().wait_for(std::chrono::seconds(10)) ==
            std::future_status::ready);  // the worker is inside file 0

    auto cancel = http_post(ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/cancel");
    REQUIRE(cancel != nullptr);
    REQUIRE(cancel->status == 200);  // flag taken; the job is still running here
    REQUIRE(json::parse(cancel->body)["status"].get<std::string>() == "running");

    release.set_value();
    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "cancelled");
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");  // kept...
    REQUIRE(job["files"][1]["outcome"].get<std::string>() == "not-run");  // never reached

    // ...and the completed file's artifact is downloadable; the not-run file's is not.
    auto dl0 = http_get(
        ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    REQUIRE(dl0 != nullptr);
    REQUIRE(dl0->status == 200);
    REQUIRE(dl0->body == tiny);
    auto dl1 = http_get(
        ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/files/1/image?kind=cleaned");
    REQUIRE(dl1 != nullptr);
    REQUIRE(dl1->status == 404);
}

TEST_CASE("invalid options combination (legacy + rect) is 400 invalid_combination",
          "[gui][gui-server]") {
    ServerCtx ctx;
    auto res = http_post_job(ctx.port(), ctx.token(), {{"a.png", small_png_bytes()}},
                             R"({"legacy":true,"rect":[16,16,48,48]})");
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 400);
    REQUIRE(json::parse(res->body)["error"]["code"].get<std::string>() ==
            "invalid_combination");
}

TEST_CASE("unknown job id is 404 unknown_job", "[gui][gui-server]") {
    ServerCtx ctx;
    auto get = http_get(ctx.port(), "/" + ctx.token() + "/api/jobs/deadbeefdead");
    REQUIRE(get != nullptr);
    REQUIRE(get->status == 404);
    REQUIRE(json::parse(get->body)["error"]["code"].get<std::string>() == "unknown_job");

    auto cancel = http_post(ctx.port(), "/" + ctx.token() + "/api/jobs/deadbeefdead/cancel");
    REQUIRE(cancel != nullptr);
    REQUIRE(cancel->status == 404);
    REQUIRE(json::parse(cancel->body)["error"]["code"].get<std::string>() == "unknown_job");
}

TEST_CASE("job list returns this run's jobs newest first", "[gui][gui-server]") {
    ServerCtx ctx;
    ctx.manager().set_processor_for_tests([](GuiFile& f, const JobOptions&, const fs::path&) {
        f.outcome = FileOutcome::Removed;  // instant: no disk work needed here
        f.has_clean = true;
        return f;
    });
    const std::string png = small_png_bytes();
    std::vector<std::string> ids;
    for (const char* name : {"a.png", "b.png", "c.png"}) {
        auto res = http_post_job(ctx.port(), ctx.token(), {{name, png}});
        REQUIRE(res != nullptr);
        REQUIRE(res->status == 200);
        ids.push_back(json::parse(res->body)["job_id"].get<std::string>());
    }
    const auto arr = wait_list_all_terminal(ctx.port(), ctx.token(), ids);
    REQUIRE(arr.size() == 3);
    REQUIRE(arr[0]["job_id"].get<std::string>() == ids[2]);  // newest first
    REQUIRE(arr[1]["job_id"].get<std::string>() == ids[1]);
    REQUIRE(arr[2]["job_id"].get<std::string>() == ids[0]);
    REQUIRE(arr[0].contains("created"));
    REQUIRE(arr[0]["file_count"].get<int>() == 1);
}

TEST_CASE("a pinned port already in use fails the run with rc 1", "[gui][gui-server]") {
    // A scratch listener holds the port (bound is enough: GuiServer's socket
    // sets only SO_REUSEADDR, so the bind cannot share an occupied port).
    httplib::Server scratch;
    const int port = scratch.bind_to_any_port("127.0.0.1");
    REQUIRE(port > 0);

    GuiServer srv;
    const int rc = srv.run(GuiServerConfig{port, false, ""},
                           [](httplib::Server&, const std::string&) {});
    REQUIRE(rc == 1);  // stderr "port in use" path; no banner, no listen
}

TEST_CASE("POST /api/shutdown answers 200 and ends the run loop cleanly", "[gui][gui-server]") {
    // The page's Quit button: 200 {"stopping":true}, the graceful-stop hook
    // fires, the accept loop exits (srv_done_), and the run returns 0. The
    // ctx dtor then joins; the fixture hook is the Ctrl-C-equivalent path.
    ServerCtx ctx;
    auto res = http_post(ctx.port(), "/" + ctx.token() + "/api/shutdown");
    REQUIRE(res);
    REQUIRE(res->status == 200);
    REQUIRE(res->body == R"({"stopping":true})");
    REQUIRE(ctx.shutdown_called());

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!ctx.srv_done() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE(ctx.srv_done());
    ctx.shutdown();
    REQUIRE(ctx.run_rc() == 0);
}

TEST_CASE("GET /api/jobs/{id} returns multi-pass and residual cleanup telemetry",
          "[gui][gui-server]") {
    ServerCtx ctx;
    // Use V2 marks so single-pass runs exactly 1 pass and 2x stacked runs >=2 passes
    // (V1 small alpha=0.50 matched by V2 alpha=0.30 legitimately runs 2 passes).
    cv::Mat single_v2(500, 500, CV_8UC3, cv::Scalar(90, 90, 90));
    cv::Mat stacked_v2(500, 500, CV_8UC3, cv::Scalar(90, 90, 90));
    {
        WatermarkEngine engine;
        const cv::Mat& v2_small = engine.get_still_alpha(WatermarkSize::Small, WatermarkVariant::V2);
        const cv::Point pos = get_watermark_config(500, 500, WatermarkVariant::V2).get_position(500, 500);
        add_watermark_alpha_blend(single_v2, v2_small, pos);
        add_watermark_alpha_blend(stacked_v2, v2_small, pos);
        add_watermark_alpha_blend(stacked_v2, v2_small, pos);
    }

    auto res = http_post_job(ctx.port(), ctx.token(),
                             {{"marked.png", encode_png(single_v2)},
                              {"stacked.png", encode_png(stacked_v2)},
                              {"clean.png", encode_png(busy_mat())},
                              {"notes.txt", "this is not an image"}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();

    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "done");
    REQUIRE(job["files"].size() == 4);

    // Single-pass removed file.
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");
    REQUIRE(job["files"][0]["passes"].get<int>() == 1);
    REQUIRE(job["files"][0]["effective_passes"].get<float>() >= 0.9f);
    REQUIRE(job["files"][0]["residual_cleaned"].is_boolean());

    // 2x stacked removed file.
    REQUIRE(job["files"][1]["outcome"].get<std::string>() == "removed");
    REQUIRE(job["files"][1]["passes"].get<int>() >= 2);
    REQUIRE(job["files"][1]["effective_passes"].get<float>() >= 1.5f);
    REQUIRE(job["files"][1]["residual_cleaned"].is_boolean());

    // No-watermark file: zero/false telemetry.
    REQUIRE(job["files"][2]["outcome"].get<std::string>() == "no-watermark");
    REQUIRE(job["files"][2]["passes"].get<int>() == 0);
    REQUIRE(job["files"][2]["effective_passes"].get<float>() == 0.0f);
    REQUIRE(job["files"][2]["residual_cleaned"].get<bool>() == false);

    // Sniff-rejected failed file: zero/false telemetry.
    REQUIRE(job["files"][3]["outcome"].get<std::string>() == "failed");
    REQUIRE(job["files"][3]["passes"].get<int>() == 0);
    REQUIRE(job["files"][3]["effective_passes"].get<float>() == 0.0f);
    REQUIRE(job["files"][3]["residual_cleaned"].get<bool>() == false);
}

TEST_CASE("GET /api/jobs/{id}/download.zip bundles cleaned files as valid STORE ZIP",
          "[gui][gui-server]") {
    ServerCtx ctx;
    const std::string png = encode_png(marked_mat());
    auto res = http_post_job(ctx.port(), ctx.token(),
                             {{"marked.png", png}, {"marked.png", png}});
    REQUIRE(res != nullptr);
    REQUIRE(res->status == 200);
    const std::string id = json::parse(res->body)["job_id"].get<std::string>();

    const auto job = wait_job_terminal(ctx.port(), ctx.token(), id);
    REQUIRE(job["status"].get<std::string>() == "done");
    REQUIRE(job["files"].size() == 2);
    REQUIRE(job["files"][0]["outcome"].get<std::string>() == "removed");
    REQUIRE(job["files"][1]["outcome"].get<std::string>() == "removed");

    auto dl0 = http_get(ctx.port(),
                        "/" + ctx.token() + "/api/jobs/" + id + "/files/0/image?kind=cleaned");
    auto dl1 = http_get(ctx.port(),
                        "/" + ctx.token() + "/api/jobs/" + id + "/files/1/image?kind=cleaned");
    REQUIRE(dl0 != nullptr);
    REQUIRE(dl0->status == 200);
    REQUIRE(dl1 != nullptr);
    REQUIRE(dl1->status == 200);

    auto zip_res = http_get(ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/download.zip");
    REQUIRE(zip_res != nullptr);
    REQUIRE(zip_res->status == 200);
    REQUIRE(zip_res->get_header_value("Content-Type") == "application/zip");
    REQUIRE(zip_res->get_header_value("Content-Disposition") ==
            "attachment; filename=\"wmr-" + id + "-cleaned.zip\"");
    check_no_cors(*zip_res);

    const std::string& z = zip_res->body;
    REQUIRE(z.size() > 30 + 46 + 22);
    // Starts with PK\x03\x04 local header and ends with 22-byte PK\x05\x06 EOCD.
    REQUIRE(read_le32(z, 0) == 0x04034b50u);
    const std::size_t eocd_off = z.size() - 22;
    REQUIRE(read_le32(z, eocd_off) == 0x06054b50u);
    REQUIRE(read_le16(z, eocd_off + 4) == 0);
    REQUIRE(read_le16(z, eocd_off + 6) == 0);
    REQUIRE(read_le16(z, eocd_off + 8) == 2);
    REQUIRE(read_le16(z, eocd_off + 10) == 2);
    const std::uint32_t cd_size = read_le32(z, eocd_off + 12);
    const std::uint32_t cd_off = read_le32(z, eocd_off + 16);
    REQUIRE(read_le16(z, eocd_off + 20) == 0);
    REQUIRE(static_cast<std::size_t>(cd_off) + cd_size == eocd_off);

    struct ParsedEntry {
        std::string name;
        std::string payload;
        std::uint32_t crc32 = 0;
        std::uint32_t local_off = 0;
    };
    std::vector<ParsedEntry> entries;
    std::size_t cur = 0;
    for (int i = 0; i < 2; ++i) {
        REQUIRE(cur + 30 <= cd_off);
        REQUIRE(read_le32(z, cur) == 0x04034b50u);
        REQUIRE(read_le16(z, cur + 4) == 20);
        REQUIRE(read_le16(z, cur + 6) == 0x0800u);
        REQUIRE(read_le16(z, cur + 8) == 0);
        const std::uint32_t crc = read_le32(z, cur + 14);
        const std::uint32_t comp_sz = read_le32(z, cur + 18);
        const std::uint32_t uncomp_sz = read_le32(z, cur + 22);
        const std::uint16_t name_len = read_le16(z, cur + 26);
        const std::uint16_t extra_len = read_le16(z, cur + 28);
        REQUIRE(comp_sz == uncomp_sz);
        REQUIRE(cur + 30 + name_len + extra_len + comp_sz <= cd_off);
        ParsedEntry e;
        e.local_off = static_cast<std::uint32_t>(cur);
        e.crc32 = crc;
        e.name = z.substr(cur + 30, name_len);
        e.payload = z.substr(cur + 30 + name_len + extra_len, comp_sz);
        REQUIRE(test_crc32(e.payload) == crc);
        cur += 30 + name_len + extra_len + comp_sz;
        entries.push_back(std::move(e));
    }
    REQUIRE(cur == cd_off);

    // Verify Central Directory entries match the local headers.
    std::size_t cd_cur = cd_off;
    for (int i = 0; i < 2; ++i) {
        REQUIRE(cd_cur + 46 <= eocd_off);
        REQUIRE(read_le32(z, cd_cur) == 0x02014b50u);
        REQUIRE(read_le16(z, cd_cur + 4) == 20);
        REQUIRE(read_le16(z, cd_cur + 6) == 20);
        REQUIRE(read_le16(z, cd_cur + 8) == 0x0800u);
        REQUIRE(read_le16(z, cd_cur + 10) == 0);
        REQUIRE(read_le32(z, cd_cur + 16) == entries[i].crc32);
        REQUIRE(read_le32(z, cd_cur + 20) == entries[i].payload.size());
        REQUIRE(read_le32(z, cd_cur + 24) == entries[i].payload.size());
        const std::uint16_t name_len = read_le16(z, cd_cur + 28);
        const std::uint16_t extra_len = read_le16(z, cd_cur + 30);
        const std::uint16_t comment_len = read_le16(z, cd_cur + 32);
        REQUIRE(read_le32(z, cd_cur + 42) == entries[i].local_off);
        REQUIRE(cd_cur + 46 + name_len + extra_len + comment_len <= eocd_off);
        REQUIRE(z.substr(cd_cur + 46, name_len) == entries[i].name);
        cd_cur += 46 + name_len + extra_len + comment_len;
    }
    REQUIRE(cd_cur == eocd_off);

    REQUIRE(entries[0].name == "marked_clean.png");
    REQUIRE(entries[0].payload == dl0->body);
    REQUIRE(entries[1].name == "marked_2_clean.png");
    REQUIRE(entries[1].payload == dl1->body);

    // Unknown job id -> 404 unknown_job.
    {
        auto unk = http_get(ctx.port(), "/" + ctx.token() + "/api/jobs/deadbeefdead/download.zip");
        REQUIRE(unk != nullptr);
        REQUIRE(unk->status == 404);
        REQUIRE(json::parse(unk->body)["error"]["code"].get<std::string>() == "unknown_job");
    }

    // Job with only a no-watermark file -> 404 no_cleaned_files.
    {
        auto nw_post = http_post_job(ctx.port(), ctx.token(),
                                     {{"clean.png", encode_png(busy_mat())}});
        REQUIRE(nw_post != nullptr);
        REQUIRE(nw_post->status == 200);
        const std::string nw_id = json::parse(nw_post->body)["job_id"].get<std::string>();
        const auto nw_job = wait_job_terminal(ctx.port(), ctx.token(), nw_id);
        REQUIRE(nw_job["files"][0]["outcome"].get<std::string>() == "no-watermark");

        auto nw_zip = http_get(ctx.port(),
                               "/" + ctx.token() + "/api/jobs/" + nw_id + "/download.zip");
        REQUIRE(nw_zip != nullptr);
        REQUIRE(nw_zip->status == 404);
        REQUIRE(json::parse(nw_zip->body)["error"]["code"].get<std::string>() ==
                "no_cleaned_files");
    }

    // Security gates: bad token -> 404; cross-site fetch -> 403.
    {
        std::string bad_token = ctx.token();
        bad_token.back() = bad_token.back() == '0' ? '1' : '0';
        auto bad = http_get(ctx.port(), "/" + bad_token + "/api/jobs/" + id + "/download.zip");
        REQUIRE(bad != nullptr);
        REQUIRE(bad->status == 404);
        check_no_cors(*bad);
    }
    {
        auto xsite = http_get(ctx.port(), "/" + ctx.token() + "/api/jobs/" + id + "/download.zip",
                              httplib::Headers{{"Sec-Fetch-Site", "cross-site"}});
        REQUIRE(xsite != nullptr);
        REQUIRE(xsite->status == 403);
        check_no_cors(*xsite);
    }
}

TEST_CASE("POST /api/macos/cli-link returns 404 not_applicable outside a .app bundle", "[gui][gui-server]") {
    ServerCtx ctx;
    // Test runner binary is not inside a .app bundle, so /api/version omits
    // macos_app and POST /api/macos/cli-link refuses with 404 not_applicable.
    auto ver = http_get(ctx.port(), "/" + ctx.token() + "/api/version");
    REQUIRE(ver != nullptr);
    REQUIRE(ver->status == 200);
    const auto vj = json::parse(ver->body);
    REQUIRE_FALSE(vj.contains("macos_app"));

    httplib::Client cli("127.0.0.1", ctx.port());
    cli.set_read_timeout(5, 0);
    auto r = cli.Post("/" + ctx.token() + "/api/macos/cli-link",
                      httplib::Headers{{"Sec-Fetch-Site", "same-origin"}},
                      R"({"action":"install"})", "application/json");
    REQUIRE(r != nullptr);
    REQUIRE(r->status == 404);
    REQUIRE(json::parse(r->body)["error"]["code"].get<std::string>() == "not_applicable");
}
