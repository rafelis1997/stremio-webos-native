#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace stremio {

// Local HTTP/JSON AI Control Server (http://127.0.0.1:19870) + Native webOS Deeplink Router (stremionative://...)
// Lets an external TV AI assistant inspect live state, query catalogs/meta/streams, and navigate/play with zero OCR!
class ControlApi {
public:
    static ControlApi& instance();

    // Starts the background POSIX HTTP server on 127.0.0.1:<port>
    bool start(uint16_t port = 19870);
    void stop();
    bool isRunning() const { return running_.load(); }
    uint16_t port() const { return port_; }

    // Dispatches a stremionative:// URI (safe to call from any thread)
    bool dispatchDeeplinkUri(const std::string& uri, std::string* outMessage = nullptr);

    // Parses a raw webOS launch payload (argv[1] JSON {"uri":"..."} or {"action":"..."} or raw URI)
    bool handleLaunchPayload(const std::string& raw, std::string* outMessage = nullptr);

private:
    ControlApi() = default;
    ~ControlApi();

    void serverLoop();
    void handleClient(int clientFd);

    std::atomic<bool> running_{false};
    int listenFd_  = -1;
    uint16_t port_ = 19870;
    std::thread thread_;
};

} // namespace stremio
