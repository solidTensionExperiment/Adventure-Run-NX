// platform/https_switch.cpp - HTTPS with the console's own TLS (libnx's ssl service), as much of it as updater_switch.cpp needs.
//
// * Only GitHub's hosts, only https, and the certificate is always checked: against the console's list and against
//   update_roots.pem, because the list of an older system does not have the authorities GitHub uses today. The date is not
//   checked: the clock of a console that never meets Nintendo's servers is often wrong.
// * Everything has a time limit. The connection is non-blocking, so a network that has gone away costs this thread a few
//   seconds and nobody else anything.
#include "https_switch.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <switch.h>

__asm__(".section .rodata.update_roots,\"a\"\n"
        ".global bar_update_roots\n"
        "bar_update_roots:\n"
        ".incbin \"" BAR_UPDATE_ROOTS "\"\n"
        ".global bar_update_roots_end\n"
        "bar_update_roots_end:\n"
        ".byte 0\n"
        ".previous\n");
extern "C" const char bar_update_roots[], bar_update_roots_end[];

namespace {
    constexpr int kConnect = 10000, kIdle = 15000;      // ms
    constexpr int kRefused = 3000;                      // how long an error that is not "wait" may repeat itself
    constexpr size_t kHeader = 16 * 1024;
    constexpr int kMoves = 5;
    constexpr u32 kWouldBlock = 204;                    // the ssl service's description of PR_WOULD_BLOCK_ERROR

    int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::string code(const char* what, Result rc) {
        char text[96];
        std::snprintf(text, sizeof(text), "%s failed (0x%x)", what, rc);
        return text;
    }

    bool ends_with(const std::string& s, const char* end) {
        const size_t n = std::strlen(end);
        return s.size() >= n && s.compare(s.size() - n, n, end) == 0;
    }

    bool allowed(const std::string& host) {
#if defined(BAR_HOSTTEST)
        if (std::getenv("BAR_HOSTTEST_UPDATE_URL") != nullptr && host == "localhost") return true;
#endif
        return host == "github.com" || ends_with(host, ".githubusercontent.com");
    }

    bool take_apart(const std::string& url, std::string& host, std::string& port, std::string& path) {
        constexpr char kScheme[] = "https://";
        if (url.compare(0, sizeof(kScheme) - 1, kScheme) != 0) return false;
        const size_t from = sizeof(kScheme) - 1, slash = url.find('/', from);
        if (slash == std::string::npos) return false;
        host = url.substr(from, slash - from);
        path = url.substr(slash);
        port = "443";
        const size_t colon = host.find(':');
        if (colon != std::string::npos) {
            port = host.substr(colon + 1);
            host.resize(colon);
        }
        // Nothing that could end the request's line.
        return std::all_of(path.begin(), path.end(), [](unsigned char c) { return c > 0x20 && c < 0x7F; });
    }

    struct Socket {
        int fd = -1;
        ~Socket() { if (fd >= 0) close(fd); }
        // False after `ms` without the event.
        bool wait(short event, int ms) const {
            pollfd p{fd, event, 0};
            return poll(&p, 1, ms) > 0;
        }
    };

    std::string open_socket(Socket& s, const std::string& host, const std::string& port, const std::atomic<bool>& stop) {
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        const int error = getaddrinfo(host.c_str(), port.c_str(), &hints, &found);
        if (error != 0 || found == nullptr) return "no address for " + host;
        std::string problem = "no connection to " + host;
        for (const addrinfo* a = found; a != nullptr && !stop.load(); a = a->ai_next) {
            const int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (fd < 0) continue;
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            const int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            bool there = connect(fd, a->ai_addr, a->ai_addrlen) == 0;
            if (!there && errno == EINPROGRESS) {
                const int64_t until = now_ms() + kConnect;
                pollfd p{fd, POLLOUT, 0};
                while (!stop.load() && now_ms() < until && poll(&p, 1, 100) == 0) {}
                int left = 0;
                socklen_t size = sizeof(left);
                there = (p.revents & POLLOUT) != 0 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &left, &size) == 0 && left == 0;
            }
            if (there) {
                s.fd = fd;
                problem.clear();
                break;
            }
            close(fd);
        }
        freeaddrinfo(found);
        return problem;
    }

    struct Tls {
        SslContext context{};
        SslConnection connection{};
        bool has_context = false, has_connection = false;
        ~Tls() {
            if (has_connection) sslConnectionClose(&connection);
            if (has_context) sslContextClose(&context);
        }

        // Calls `step` until it succeeds. "Wait" is waited for up to kIdle, anything else is only tried again for a moment: not
        // every system version is known to say "wait" with the same number.
        template <typename F> std::string insist(const Socket& s, const char* what, short event, const std::atomic<bool>& stop, int64_t until, F step) {
            const int64_t idle = now_ms() + kIdle;
            int64_t refused = 0;
            for (;;) {
                const Result rc = step();
                if (R_SUCCEEDED(rc)) return {};
                const int64_t now = now_ms();
                if (stop.load()) return "stopped";
                if (R_DESCRIPTION(rc) == kWouldBlock) {
                    refused = 0;
                    if (!s.wait(event, 100) && now >= std::min(idle, until)) return std::string(what) + ": nothing moves";
                    if (now >= until) return std::string(what) + ": out of time";
                    continue;
                }
                if (refused == 0) refused = now;
                if (now - refused >= kRefused || now >= until) return code(what, rc);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }

        std::string open(const Socket& s, const std::string& host, const std::atomic<bool>& stop, int64_t until) {
            Result rc = sslCreateContext(&context, SslVersion_TlsV12);
            if (R_FAILED(rc)) return code("TLS context", rc);
            has_context = true;
            rc = sslContextImportServerPki(&context, bar_update_roots, (u32)(bar_update_roots_end - bar_update_roots), SslCertificateFormat_Pem, nullptr);
            if (R_FAILED(rc)) std::printf("[bar-nx] update: %s; the console's own list has to do\n", code("import of the authorities", rc).c_str());
            rc = sslContextCreateConnection(&context, &connection);
            if (R_FAILED(rc)) return code("TLS connection", rc);
            has_connection = true;
            // The socket stays this program's, to wait on and to close.
            rc = sslConnectionSetOption(&connection, SslOptionType_DoNotCloseSocket, true);
            if (R_FAILED(rc)) return code("TLS option", rc);
            errno = 0;
            if (socketSslConnectionSetSocketDescriptor(&connection, s.fd) < 0 && errno != ENOENT) return "TLS socket failed";
            rc = sslConnectionSetHostName(&connection, host.c_str(), (u32)host.size());
            if (R_FAILED(rc)) return code("TLS host name", rc);
            rc = sslConnectionSetVerifyOption(&connection, SslVerifyOption_PeerCa | SslVerifyOption_HostName);
            if (R_FAILED(rc)) return code("TLS verification", rc);
            rc = sslConnectionSetIoMode(&connection, SslIoMode_NonBlocking);
            if (R_FAILED(rc)) return code("TLS mode", rc);
            return insist(s, "TLS handshake", POLLIN, stop, until, [&] { return sslConnectionDoHandshake(&connection, nullptr, nullptr, nullptr, 0); });
        }

        // 0 bytes: the other side has closed the connection.
        std::string read(const Socket& s, uint8_t* to, size_t room, size_t& got, const std::atomic<bool>& stop, int64_t until) {
            u32 n = 0;
            const std::string problem = insist(s, "read", POLLIN, stop, until, [&] { return sslConnectionRead(&connection, to, (u32)room, &n); });
            got = n;
            return problem;
        }

        std::string write(const Socket& s, const std::string& text, const std::atomic<bool>& stop, int64_t until) {
            for (size_t done = 0; done < text.size();) {
                u32 n = 0;
                const std::string problem = insist(s, "write", POLLOUT, stop, until, [&] {
                    return sslConnectionWrite(&connection, text.data() + done, (u32)(text.size() - done), &n);
                });
                if (!problem.empty()) return problem;
                if (n == 0) return "write: closed";
                done += n;
            }
            return {};
        }
    };

    // The value of a header, "" for none. The names are compared without case.
    std::string header(const std::string& head, const char* name) {
        const size_t n = std::strlen(name);
        for (size_t line = head.find("\r\n"); line != std::string::npos; line = head.find("\r\n", line + 2)) {
            const size_t from = line + 2;
            if (from + n >= head.size() || head[from + n] != ':' || strncasecmp(head.c_str() + from, name, n) != 0) continue;
            const size_t end = head.find("\r\n", from);
            std::string value = head.substr(from + n + 1, end == std::string::npos ? std::string::npos : end - from - n - 1);
            value.erase(0, value.find_first_not_of(" \t") == std::string::npos ? value.size() : value.find_first_not_of(" \t"));
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
            return value;
        }
        return {};
    }
}

bar::nx::Https::Https() {
    Result rc = socketInitializeDefault();
    sockets_ = R_SUCCEEDED(rc);
    if (!sockets_) {
        problem_ = code("sockets", rc);
        return;
    }
    rc = sslInitialize(3);
    tls_ = R_SUCCEEDED(rc);
    if (!tls_) problem_ = code("ssl", rc);
}

bar::nx::Https::~Https() {
    if (tls_) sslExit();
    if (sockets_) socketExit();
}

std::string bar::nx::Https::get(const std::string& url, const Sink& sink, const std::atomic<bool>& stop, int seconds) {
    if (!problem_.empty()) return problem_;
    const int64_t until = now_ms() + (int64_t)seconds * 1000;
    std::string next = url;
    for (int i = 0; i <= kMoves; i++) {
        std::string host, port, path, moved;
        if (!take_apart(next, host, port, path) || !allowed(host)) return "an address that is not GitHub's";
        const std::string problem = one(host, port, path, sink, stop, until, moved);
        if (!problem.empty() || moved.empty()) return problem;
        next = moved[0] == '/' ? next.substr(0, next.find('/', 8)) + moved : moved;
    }
    return "moved too often";
}

std::string bar::nx::Https::one(const std::string& host, const std::string& port, const std::string& path, const Sink& sink,
                                const std::atomic<bool>& stop, int64_t until, std::string& moved) {
    Socket s;       // closed after the TLS connection that uses it
    std::string problem = open_socket(s, host, port, stop);
    if (!problem.empty()) return stop.load() ? "stopped" : problem;
    Tls tls;
    problem = tls.open(s, host, stop, until);
    if (!problem.empty()) return problem;
    problem = tls.write(s, "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUser-Agent: homebrew-updater\r\nAccept: */*\r\n"
                           "Accept-Encoding: identity\r\nConnection: close\r\n\r\n", stop, until);
    if (!problem.empty()) return problem;

    std::vector<uint8_t> buffer(64 * 1024);
    std::string head;
    size_t got = 0, body = 0;
    for (;;) {
        problem = tls.read(s, buffer.data(), buffer.size(), got, stop, until);
        if (!problem.empty()) return problem;
        if (got == 0) return "the answer broke off";
        const size_t before = head.size();
        head.append(reinterpret_cast<const char*>(buffer.data()), got);
        const size_t end = head.find("\r\n\r\n");
        if (end != std::string::npos) {
            body = end + 4 - before;        // where it starts in the buffer
            head.resize(end);
            break;
        }
        if (head.size() > kHeader) return "a header without an end";
    }
    if (head.compare(0, 7, "HTTP/1.") != 0 || head.size() < 12) return "not an HTTP answer";
    const int status = std::atoi(head.c_str() + 9);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        moved = header(head, "location");
        return moved.empty() ? "moved without an address" : "";
    }
    if (status != 200) return "HTTP " + std::to_string(status);
    if (strcasecmp(header(head, "transfer-encoding").c_str(), "chunked") == 0) return "an answer in chunks";
    const std::string said = header(head, "content-length");
    const int64_t length = said.empty() ? -1 : std::atoll(said.c_str());
    if (sink.begin && !sink.begin(length)) return "not wanted";
    int64_t arrived = 0;
    for (;;) {
        size_t size = got - body;
        if (length >= 0 && (int64_t)size > length - arrived) size = (size_t)(length - arrived);
        if (size > 0 && !sink.data(buffer.data() + body, size)) return stop.load() ? "stopped" : "not wanted";
        arrived += (int64_t)size;
        if (length >= 0 && arrived >= length) return {};
        body = 0;
        problem = tls.read(s, buffer.data(), buffer.size(), got, stop, until);
        if (!problem.empty()) return problem;
        if (got == 0) return length < 0 ? "" : "the answer broke off";
    }
}
