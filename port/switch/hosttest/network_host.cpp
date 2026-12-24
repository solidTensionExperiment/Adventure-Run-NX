// hosttest/network_host.cpp - what platform/updater_switch.cpp, https_switch.cpp and restart_switch.cpp need of the console: the
// state of its network, its TLS service on top of the PC's OpenSSL 3 (found at run time, so no -dev package is needed), its
// SHA-256, and the loader that starts the next program.
//
//   BAR_HOSTTEST_NETWORK=<n>         how the console's network is: 0 none, 1 connected (unset), 2 connected after 3 s
//   BAR_HOSTTEST_UPDATE_URL=<url>/   in place of the releases' address, for hosttest/update_server.py
//   BAR_HOSTTEST_UPDATE_CA=<pem>     an authority for that server
//   BAR_HOSTTEST_NRO=<sdmc:/...nro>  the file that stands for the program; unset, nothing is looked for
//   BAR_HOSTTEST_CARD=<fault>        full: no room for the update; breaks: writing it fails; stuck: it cannot be moved to its place
//   BAR_HOSTTEST_HANGING_THREAD=1    a thread that never ends, so the restart has to fall back to the normal exit
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <pthread.h>
#include <unistd.h>

#include <switch.h>

namespace {
    void* library(const char* name) {
        void* const l = dlopen(name, RTLD_NOW);
        if (l == nullptr) std::fprintf(stderr, "[hosttest] %s\n", dlerror());
        return l;
    }
    void* ssl_library() { static void* const l = library("libssl.so.3"); return l; }
    void* crypto_library() { static void* const l = library("libcrypto.so.3"); return l; }
    template <typename F> F* of(void* l, const char* name) {
        F* const f = reinterpret_cast<F*>(dlsym(l, name));
        if (f == nullptr) std::fprintf(stderr, "[hosttest] no %s\n", name);
        return f;
    }
#define SSL_FN(result, name, ...) static auto* const name = of<result(__VA_ARGS__)>(ssl_library(), #name)
#define CRYPTO_FN(result, name, ...) static auto* const name = of<result(__VA_ARGS__)>(crypto_library(), #name)

    bool card(const char* fault, const char* path, const char* end) {
        static const char* const v = std::getenv("BAR_HOSTTEST_CARD");
        const size_t n = std::strlen(path), m = std::strlen(end);
        return v != nullptr && std::strcmp(v, fault) == 0 && n >= m && std::strcmp(path + n - m, end) == 0;
    }

    constexpr Result kWait = MAKERESULT(123, 204), kFailed = MAKERESULT(123, 1);

    void add_roots(void* context, const char* pem, int size) {
        CRYPTO_FN(void*, BIO_new_mem_buf, const void*, int);
        CRYPTO_FN(int, BIO_free, void*);
        CRYPTO_FN(void*, PEM_read_bio_X509, void*, void*, void*, void*);
        CRYPTO_FN(int, X509_STORE_add_cert, void*, void*);
        CRYPTO_FN(void, X509_free, void*);
        CRYPTO_FN(void, ERR_clear_error, void);
        SSL_FN(void*, SSL_CTX_get_cert_store, const void*);
        void* const bio = BIO_new_mem_buf(pem, size);
        while (void* const x = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr)) {
            X509_STORE_add_cert(SSL_CTX_get_cert_store(context), x);
            X509_free(x);
        }
        ERR_clear_error();
        BIO_free(bio);
    }

    Result outcome(void* ssl, int rc, u32* size) {
        SSL_FN(int, SSL_get_error, const void*, int);
        if (size != nullptr) *size = rc > 0 ? (u32)rc : 0;
        if (rc > 0) return 0;
        const int error = SSL_get_error(ssl, rc);
        if (error == 2 || error == 3) return kWait;         // WANT_READ, WANT_WRITE
        return error == 6 ? 0 : kFailed;                    // ZERO_RETURN: closed
    }
}

extern "C" {

// In place of the C library's, for the card's faults.
int rename(const char* from, const char* to) noexcept {
    if (card("stuck", from, ".new")) return errno = EIO, -1;
    return (int)syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, to, 1);       // RENAME_NOREPLACE, as on the console
}
int statvfs(const char* path, struct statvfs* s) noexcept {
    static auto* const real = reinterpret_cast<int (*)(const char*, struct statvfs*)>(dlsym(RTLD_NEXT, "statvfs"));
    const int rc = real(path, s);
    if (card("full", path, ".nro")) s->f_bavail = 1000;
    return rc;
}
std::FILE* fopen(const char* path, const char* mode) {
    static auto* const real = reinterpret_cast<std::FILE* (*)(const char*, const char*)>(dlsym(RTLD_NEXT, "fopen"));
    return real(card("breaks", path, ".new") && mode[0] == 'w' ? "/dev/full" : path, mode);
}

void bar_nx_place_thread(const char* name) { pthread_setname_np(pthread_self(), name); }
void __attribute__((noreturn)) bar_nx_exit_thread(void) { pthread_exit(nullptr); }

// Mesa's own threads end with its context; the main one is not counted.
int bar_nx_join_threads(int ms) {
    for (;; ms -= 10) {
        int count = -1;
        std::string names;
        if (DIR* const d = opendir("/proc/self/task")) {
            while (const dirent* e = readdir(d)) {
                if (e->d_name[0] == '.') continue;
                count++;
                char name[64] = "";
                if (std::FILE* f = std::fopen((std::string("/proc/self/task/") + e->d_name + "/comm").c_str(), "r")) {
                    if (std::fgets(name, sizeof(name), f) != nullptr) names += std::string(" ") + std::strtok(name, "\n");
                    std::fclose(f);
                }
            }
            closedir(d);
        }
        if (count <= 0 || ms <= 0) {
            if (count > 0) std::fprintf(stderr, "[hosttest] threads left:%s\n", names.c_str());
            return count;
        }
        usleep(10000);
    }
}

Result nifmInitialize(NifmServiceType) {
    if (std::getenv("BAR_HOSTTEST_HANGING_THREAD") != nullptr) std::thread([] { for (;;) sleep(1); }).detach();
    return 0;
}
void nifmExit(void) {}
Result nifmGetInternetConnectionStatus(NifmInternetConnectionType* type, u32* strength, NifmInternetConnectionStatus* status) {
    static const char* const v = std::getenv("BAR_HOSTTEST_NETWORK");
    static const int kind = v != nullptr ? std::atoi(v) : 1;
    static const auto start = std::chrono::steady_clock::now();
    const bool there = kind == 1 || (kind == 2 && std::chrono::steady_clock::now() - start > std::chrono::seconds(3));
    *type = NifmInternetConnectionType_WiFi;
    *strength = 3;
    *status = there ? NifmInternetConnectionStatus_Connected : NifmInternetConnectionStatus_ConnectingUnknown1;
    return kind == 0 ? 1 : 0;
}

Result sslInitialize(u32) { return ssl_library() != nullptr && crypto_library() != nullptr ? 0 : kFailed; }
void sslExit(void) {}
Result sslCreateContext(SslContext* c, u32) {
    SSL_FN(void*, SSL_CTX_new, const void*);
    SSL_FN(const void*, TLS_client_method, void);
    SSL_FN(void, SSL_CTX_set_verify, void*, int, void*);
    SSL_FN(long, SSL_CTX_ctrl, void*, int, long, void*);
    c->made = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_verify(c->made, 1, nullptr);
    SSL_CTX_ctrl(c->made, 124, 0x0303, nullptr);        // SSL_CTX_set_max_proto_version(TLS 1.2)
    if (const char* const ca = std::getenv("BAR_HOSTTEST_UPDATE_CA")) {
        if (std::FILE* f = std::fopen(ca, "rb")) {
            char pem[16384];
            add_roots(c->made, pem, (int)std::fread(pem, 1, sizeof(pem), f));
            std::fclose(f);
        }
    }
    return 0;
}
void sslContextClose(SslContext* c) {
    SSL_FN(void, SSL_CTX_free, void*);
    SSL_CTX_free(c->made);
}
Result sslContextImportServerPki(SslContext* c, const void* buffer, u32 size, SslCertificateFormat, u64*) {
    add_roots(c->made, static_cast<const char*>(buffer), (int)size);
    return 0;
}
Result sslContextCreateConnection(SslContext* c, SslConnection* conn) {
    SSL_FN(void*, SSL_new, void*);
    conn->made = SSL_new(c->made);
    return conn->made != nullptr ? 0 : kFailed;
}
void sslConnectionClose(SslConnection* c) {
    SSL_FN(void, SSL_free, void*);
    SSL_free(c->made);
}
Result sslConnectionSetOption(SslConnection*, SslOptionType, bool) { return 0; }
int socketSslConnectionSetSocketDescriptor(SslConnection* c, int sockfd) {
    SSL_FN(int, SSL_set_fd, void*, int);
    errno = ENOENT;                                     // as with DoNotCloseSocket on the console
    return SSL_set_fd(c->made, sockfd) == 1 ? -1 : (errno = EIO, -1);
}
Result sslConnectionSetHostName(SslConnection* c, const char* str, u32 size) {
    SSL_FN(int, SSL_set1_host, void*, const char*);
    SSL_FN(long, SSL_ctrl, void*, int, long, void*);
    std::string host(str, size);
    SSL_ctrl(c->made, 55, 0, host.data());              // SSL_set_tlsext_host_name
    return SSL_set1_host(c->made, host.c_str()) == 1 ? 0 : kFailed;
}
Result sslConnectionSetVerifyOption(SslConnection*, u32) { return 0; }
Result sslConnectionSetIoMode(SslConnection*, SslIoMode) { return 0; }
Result sslConnectionDoHandshake(SslConnection* c, u32*, u32*, void*, u32) {
    SSL_FN(int, SSL_connect, void*);
    return outcome(c->made, SSL_connect(c->made), nullptr);
}
Result sslConnectionRead(SslConnection* c, void* buffer, u32 size, u32* out_size) {
    SSL_FN(int, SSL_read, void*, void*, int);
    return outcome(c->made, SSL_read(c->made, buffer, (int)size), out_size);
}
Result sslConnectionWrite(SslConnection* c, const void* buffer, u32 size, u32* out_size) {
    SSL_FN(int, SSL_write, void*, const void*, int);
    return outcome(c->made, SSL_write(c->made, buffer, (int)size), out_size);
}

void sha256ContextCreate(Sha256Context* out) {
    CRYPTO_FN(int, SHA256_Init, void*);
    SHA256_Init(out);
}
void sha256ContextUpdate(Sha256Context* ctx, const void* src, size_t size) {
    CRYPTO_FN(int, SHA256_Update, void*, const void*, size_t);
    SHA256_Update(ctx, src, size);
}
void sha256ContextGetHash(Sha256Context* ctx, void* dst) {
    CRYPTO_FN(int, SHA256_Final, unsigned char*, void*);
    SHA256_Final(static_cast<unsigned char*>(dst), ctx);
}

bool envHasNextLoad(void) { return true; }
Result envSetNextLoad(const char* path, const char* argv) {
    std::printf("[hosttest] the loader starts %s with %s\n", path, argv);
    return 0;
}

} // extern "C"
