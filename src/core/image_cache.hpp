#pragma once

#include <nanovg.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace stremio {

// Goroutine-style Async Image Pipeline:
// - 1 single curl_multi HTTP/2 multiplexed network reactor (up to 24 concurrent downloads on shared TLS sockets!)
// - 2 fixed CPU decode workers (libwebp / stb_image + bilinear resize + Hero vignette bake)
// - Strictly byte-budgeted GPU NanoVG texture LRU cache (default 48 MB, up to 3 uploads/frame at 60fps!)
class ImageCache {
public:
    static ImageCache& instance();

    void start(size_t decodeThreads = 2, size_t maxGpuBytes = 48 * 1024 * 1024);
    void stop();

    // Must be called on the main GL/UI thread.
    // Returns NanoVG image handle (> 0) if already in GPU cache, else 0 and queues async fetch.
    // When bakeHeroVignette=true, the worker pre-blends the #161523 left+bottom cinema vignette
    // into the texture ONCE off-thread -> renders as a single zero-overdraw opaque quad at 60fps!
    int getOrRequest(const std::string& url, int maxWidth, int maxHeight, bool bakeHeroVignette = false);

    // Returns true only after an async fetch for this URL permanently failed (404 / decode error)
    bool isFailed(const std::string& url, bool bakeHeroVignette = false);

    // Must be called on the main GL/UI thread (once per frame) to upload up to maxPerFrame
    // decoded RGBA images into GL textures and enforce the GPU LRU byte budget.
    void pumpUploads(NVGcontext* vg, int maxPerFrame = 4);

    // Returns current GPU texture cache memory in bytes (main thread).
    size_t currentGpuBytes() const { return currentGpuBytes_; }

    // Clear all cached textures (main thread).
    void clearGpu(NVGcontext* vg);

    // Update hero vignette blend color when user changes theme (e.g. OLED Black #000000)
    void setVignetteBgColor(uint8_t r, uint8_t g, uint8_t b);

private:
    ImageCache() = default;
    ~ImageCache();

    struct RequestJob {
        std::string key;
        std::string url;
        int maxWidth;
        int maxHeight;
        bool bakeHeroVignette = false;
    };

    struct RawDownloaded {
        RequestJob job;
        std::string bytes;
    };

    struct DecodedImage {
        std::string url;
        int width  = 0;
        int height = 0;
        std::vector<unsigned char> rgba;
        bool noMipmaps = false;
        bool failed    = false;
    };

    struct CacheEntry {
        std::string url;
        int nvgHandle = 0;
        size_t bytes  = 0;
    };

    void networkLoop();
    void decodeLoop();
    void evictIfNeeded(NVGcontext* vg);

    // Async curl_multi network reactor + fixed CPU decode pool state
    std::atomic<bool> running_{false};
    std::atomic<void*> multiHandle_{nullptr};
    std::thread networkThread_;
    std::vector<std::thread> decodeWorkers_;
    std::mutex jobMutex_;
    std::condition_variable jobCv_;
    std::deque<RequestJob> jobQueue_;
    std::unordered_set<std::string> inflight_;
    std::unordered_set<std::string> failedUrls_;

    // Downloaded compressed image bytes waiting for CPU decode workers
    std::mutex decodeMutex_;
    std::condition_variable decodeCv_;
    std::deque<RawDownloaded> decodeQueue_;

    // Decoded images waiting for main-thread GL upload
    std::mutex readyMutex_;
    std::deque<DecodedImage> readyQueue_;

    // Main-thread-only GPU LRU
    size_t maxGpuBytes_     = 48 * 1024 * 1024;
    size_t currentGpuBytes_ = 0;
    std::list<CacheEntry> lruList_;
    std::unordered_map<std::string, std::list<CacheEntry>::iterator> lruMap_;
};

} // namespace stremio
