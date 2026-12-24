// platform/https_switch.h - a file from the internet, for updater_switch.cpp.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace bar::nx {

// Sockets and the console's TLS, while one exists. All of it is for a thread of its own: nothing here is quick.
class Https {
public:
    Https();
    ~Https();
    Https(const Https&) = delete;
    Https& operator=(const Https&) = delete;

    struct Sink {
        std::function<bool(int64_t length)> begin;                  // -1 when the server does not say; false: not wanted
        std::function<bool(const uint8_t* data, size_t size)> data;
    };
    // "" when all of it has arrived, else what went wrong, for bar.log. Gives up when `stop` is set, when nothing has moved for
    // kIdle, and after `seconds`.
    std::string get(const std::string& url, const Sink& sink, const std::atomic<bool>& stop, int seconds);

private:
    std::string one(const std::string& host, const std::string& port, const std::string& path, const Sink& sink,
                    const std::atomic<bool>& stop, int64_t until, std::string& moved);
    bool sockets_ = false, tls_ = false;
    std::string problem_;
};

} // namespace bar::nx
