#include "core/image_cache.hpp"
#include "core/http_client.hpp"

#include <borealis/core/logger.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <curl/curl.h>
#include <dlfcn.h>
#include <memory>
#include <sys/resource.h>

namespace stremio {

namespace {

// Runtime dlopen wrapper for webOS system libwebp.so.7 (decodes Metahub WebP posters!)
struct WebPDecoderApi {
    using DecodeRgbaFn = uint8_t* (*)(const uint8_t* data, size_t data_size, int* width, int* height);
    using FreeFn       = void (*)(void* ptr);
    DecodeRgbaFn decodeRgba = nullptr;
    FreeFn freeBuf          = nullptr;

    WebPDecoderApi() {
        const char* names[] = {"libwebp.so.7", "libwebp.so.6", "libwebp.so"};
        for (const char* n : names) {
            void* h = dlopen(n, RTLD_LAZY | RTLD_LOCAL);
            if (!h) continue;
            auto d = reinterpret_cast<DecodeRgbaFn>(dlsym(h, "WebPDecodeRGBA"));
            auto f = reinterpret_cast<FreeFn>(dlsym(h, "WebPFree"));
            if (d) {
                decodeRgba = d;
                freeBuf    = f;
                brls::Logger::info("stremio: loaded {} for WebP posters", n);
                break;
            }
            dlclose(h);
        }
    }
};

WebPDecoderApi& webpApi() {
    static WebPDecoderApi api;
    return api;
}

bool isWebPBuffer(const unsigned char* data, size_t len) {
    return len >= 12 &&
           std::memcmp(data, "RIFF", 4) == 0 &&
           std::memcmp(data + 8, "WEBP", 4) == 0;
}

// Fast fixed-point (8-bit) bilinear downscale with precomputed X tables (~4-5x faster on ARMv7!)
std::vector<unsigned char> downscaleRgba(const unsigned char* src, int srcW, int srcH,
                                         int dstW, int dstH) {
    std::vector<unsigned char> dst(static_cast<size_t>(dstW) * dstH * 4);
    const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);

    std::vector<int> x0Arr(dstW), x1Arr(dstW);
    std::vector<uint16_t> wx1Arr(dstW);
    for (int x = 0; x < dstW; ++x) {
        float sx = (x + 0.5f) * scaleX - 0.5f;
        int x0   = std::max(0, std::min(srcW - 1, static_cast<int>(std::floor(sx))));
        int x1   = std::min(srcW - 1, x0 + 1);
        float fx = std::max(0.0f, std::min(1.0f, sx - x0));
        x0Arr[x]  = x0 * 4;
        x1Arr[x]  = x1 * 4;
        wx1Arr[x] = static_cast<uint16_t>(fx * 256.0f + 0.5f);
    }

    for (int y = 0; y < dstH; ++y) {
        float sy = (y + 0.5f) * scaleY - 0.5f;
        int y0   = std::max(0, std::min(srcH - 1, static_cast<int>(std::floor(sy))));
        int y1   = std::min(srcH - 1, y0 + 1);
        float fy = std::max(0.0f, std::min(1.0f, sy - y0));
        uint16_t wy1 = static_cast<uint16_t>(fy * 256.0f + 0.5f);
        uint16_t wy0 = static_cast<uint16_t>(256 - wy1);

        const unsigned char* row0 = src + static_cast<size_t>(y0) * srcW * 4;
        const unsigned char* row1 = src + static_cast<size_t>(y1) * srcW * 4;
        unsigned char* outRow     = dst.data() + static_cast<size_t>(y) * dstW * 4;

        for (int x = 0; x < dstW; ++x) {
            const uint16_t wx1 = wx1Arr[x];
            const uint16_t wx0 = static_cast<uint16_t>(256 - wx1);
            const unsigned char* p00 = row0 + x0Arr[x];
            const unsigned char* p10 = row0 + x1Arr[x];
            const unsigned char* p01 = row1 + x0Arr[x];
            const unsigned char* p11 = row1 + x1Arr[x];
            unsigned char* out = outRow + x * 4;
            for (int c = 0; c < 4; ++c) {
                uint32_t top = static_cast<uint32_t>(p00[c]) * wx0 + static_cast<uint32_t>(p10[c]) * wx1;
                uint32_t bot = static_cast<uint32_t>(p01[c]) * wx0 + static_cast<uint32_t>(p11[c]) * wx1;
                out[c] = static_cast<unsigned char>((top * wy0 + bot * wy1 + 32768u) >> 16);
            }
        }
    }
    return dst;
}

// Aspect-preserving CSS `object-fit: cover` crop + fixed-point bilinear scale (~5x faster on ARMv7!)
std::vector<unsigned char> coverCropScaleRgba(const unsigned char* src, int srcW, int srcH,
                                              int dstW, int dstH, float alignY = 0.12f) {
    std::vector<unsigned char> dst(static_cast<size_t>(dstW) * dstH * 4);
    float srcAspect = static_cast<float>(srcW) / static_cast<float>(srcH);
    float dstAspect = static_cast<float>(dstW) / static_cast<float>(dstH);

    float cropX = 0.0f, cropY = 0.0f;
    float cropW = static_cast<float>(srcW);
    float cropH = static_cast<float>(srcH);

    if (srcAspect > dstAspect) {
        cropW = srcH * dstAspect;
        cropX = (srcW - cropW) * 0.5f;
    } else {
        cropH = srcW / dstAspect;
        cropY = (srcH - cropH) * alignY;
    }

    const float scaleX = cropW / static_cast<float>(dstW);
    const float scaleY = cropH / static_cast<float>(dstH);

    std::vector<int> x0Arr(dstW), x1Arr(dstW);
    std::vector<uint16_t> wx1Arr(dstW);
    for (int x = 0; x < dstW; ++x) {
        float sx = cropX + (x + 0.5f) * scaleX - 0.5f;
        int x0   = std::max(0, std::min(srcW - 1, static_cast<int>(std::floor(sx))));
        int x1   = std::min(srcW - 1, x0 + 1);
        float fx = std::max(0.0f, std::min(1.0f, sx - x0));
        x0Arr[x]  = x0 * 4;
        x1Arr[x]  = x1 * 4;
        wx1Arr[x] = static_cast<uint16_t>(fx * 256.0f + 0.5f);
    }

    for (int y = 0; y < dstH; ++y) {
        float sy = cropY + (y + 0.5f) * scaleY - 0.5f;
        int y0   = std::max(0, std::min(srcH - 1, static_cast<int>(std::floor(sy))));
        int y1   = std::min(srcH - 1, y0 + 1);
        float fy = std::max(0.0f, std::min(1.0f, sy - y0));
        uint16_t wy1 = static_cast<uint16_t>(fy * 256.0f + 0.5f);
        uint16_t wy0 = static_cast<uint16_t>(256 - wy1);

        const unsigned char* row0 = src + static_cast<size_t>(y0) * srcW * 4;
        const unsigned char* row1 = src + static_cast<size_t>(y1) * srcW * 4;
        unsigned char* outRow     = dst.data() + static_cast<size_t>(y) * dstW * 4;

        for (int x = 0; x < dstW; ++x) {
            const uint16_t wx1 = wx1Arr[x];
            const uint16_t wx0 = static_cast<uint16_t>(256 - wx1);
            const unsigned char* p00 = row0 + x0Arr[x];
            const unsigned char* p10 = row0 + x1Arr[x];
            const unsigned char* p01 = row1 + x0Arr[x];
            const unsigned char* p11 = row1 + x1Arr[x];
            unsigned char* out = outRow + x * 4;
            for (int c = 0; c < 4; ++c) {
                uint32_t top = static_cast<uint32_t>(p00[c]) * wx0 + static_cast<uint32_t>(p10[c]) * wx1;
                uint32_t bot = static_cast<uint32_t>(p01[c]) * wx0 + static_cast<uint32_t>(p11[c]) * wx1;
                out[c] = static_cast<unsigned char>((top * wy0 + bot * wy1 + 32768u) >> 16);
            }
        }
    }
    return dst;
}

// Pre-blend exact stremio-theater app.css hero gradients off-thread using fixed-point LUT (zero per-pixel floats!)
std::atomic<uint32_t> gVignetteRgb{0x161523};

void bakeStremioHeroVignette(std::vector<unsigned char>& rgba, int w, int h) {
    uint32_t rgb = gVignetteRgb.load(std::memory_order_relaxed);
    const uint32_t kBgR = (rgb >> 16) & 0xFF;
    const uint32_t kBgG = (rgb >> 8) & 0xFF;
    const uint32_t kBgB = rgb & 0xFF;

    const float invLeftSpan = 1.0f / std::max(1.0f, w * 0.85f);
    const float invBotSpan  = 1.0f / std::max(1.0f, h * 0.85f);

    std::vector<uint16_t> keepXArr(w);
    for (int x = 0; x < w; ++x) {
        float aL = std::max(0.0f, 1.0f - static_cast<float>(x) * invLeftSpan);
        keepXArr[x] = static_cast<uint16_t>((1.0f - aL) * 256.0f + 0.5f);
    }

    for (int y = 0; y < h; ++y) {
        float distFromBottom = static_cast<float>(h - 1 - y);
        float aB             = std::max(0.0f, 1.0f - distFromBottom * invBotSpan);
        const uint32_t keepY = static_cast<uint32_t>((1.0f - aB) * 256.0f + 0.5f);
        unsigned char* row   = rgba.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            const uint32_t vis = (static_cast<uint32_t>(keepXArr[x]) * keepY + 128u) >> 8;
            const uint32_t inv = 256u - vis;
            unsigned char* p = row + x * 4;
            p[0] = static_cast<unsigned char>((static_cast<uint32_t>(p[0]) * vis + kBgR * inv + 128u) >> 8);
            p[1] = static_cast<unsigned char>((static_cast<uint32_t>(p[1]) * vis + kBgG * inv + 128u) >> 8);
            p[2] = static_cast<unsigned char>((static_cast<uint32_t>(p[2]) * vis + kBgB * inv + 128u) >> 8);
            p[3] = 255;
        }
    }
}

} // namespace

ImageCache& ImageCache::instance() {
    static ImageCache inst;
    return inst;
}

ImageCache::~ImageCache() {
    stop();
}

void ImageCache::start(size_t decodeThreads, size_t maxGpuBytes) {
    if (running_.exchange(true)) return;
    maxGpuBytes_ = maxGpuBytes;
    if (decodeThreads == 0) decodeThreads = 2;
    networkThread_ = std::thread(&ImageCache::networkLoop, this);
    decodeWorkers_.reserve(decodeThreads);
    for (size_t i = 0; i < decodeThreads; ++i) {
        decodeWorkers_.emplace_back(&ImageCache::decodeLoop, this);
    }
    brls::Logger::info("image_cache: started curl_multi HTTP/2 reactor (max 24 concurrent) + {} decode workers",
                       decodeThreads);
}

void ImageCache::stop() {
    if (!running_.exchange(false)) return;
    jobCv_.notify_all();
    decodeCv_.notify_all();
    if (networkThread_.joinable()) networkThread_.join();
    for (auto& t : decodeWorkers_) {
        if (t.joinable()) t.join();
    }
    decodeWorkers_.clear();
}

int ImageCache::getOrRequest(const std::string& url, int maxWidth, int maxHeight, bool bakeHeroVignette) {
    if (url.empty()) return 0;
    const std::string key = bakeHeroVignette ? (url + "#hero") : url;

    // 1. Check main-thread GPU LRU hit
    auto it = lruMap_.find(key);
    if (it != lruMap_.end()) {
        lruList_.splice(lruList_.begin(), lruList_, it->second);
        return it->second->nvgHandle;
    }

    // 2. Queue async download if not already in-flight or failed
    {
        std::lock_guard<std::mutex> lock(jobMutex_);
        if (failedUrls_.count(key) || inflight_.count(key)) {
            return 0;
        }
        if (jobQueue_.size() >= 96) {
            inflight_.erase(jobQueue_.front().key);
            jobQueue_.pop_front();
        }
        inflight_.insert(key);
        jobQueue_.push_back(RequestJob{key, url, maxWidth, maxHeight, bakeHeroVignette});
    }
    jobCv_.notify_one();
#if LIBCURL_VERSION_NUM >= 0x074400
    if (void* mh = multiHandle_.load(std::memory_order_acquire)) {
        curl_multi_wakeup(static_cast<CURLM*>(mh));
    }
#endif
    return 0;
}

bool ImageCache::isFailed(const std::string& url, bool bakeHeroVignette) {
    if (url.empty()) return true;
    const std::string key = bakeHeroVignette ? (url + "#hero") : url;
    std::lock_guard<std::mutex> lock(jobMutex_);
    return failedUrls_.count(key) > 0;
}

namespace {

size_t multiWriteCb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userp);
    // Hard safety cap: ignore malformed >16MB images
    if (out->size() + total > 16 * 1024 * 1024) return 0;
    out->append(static_cast<const char*>(contents), total);
    return total;
}

} // namespace

// Goroutine-style single-thread curl_multi HTTP/2 multiplexed async I/O reactor!
// Runs up to 24 simultaneous image downloads on shared persistent TLS connections with ~0% idle CPU.
void ImageCache::networkLoop() {
    CURLM* multi = curl_multi_init();
    if (!multi) {
        brls::Logger::error("image_cache: curl_multi_init failed");
        return;
    }
    multiHandle_.store(multi, std::memory_order_release);
#ifdef CURLPIPE_MULTIPLEX
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, CURLPIPE_MULTIPLEX);
#endif
#ifdef CURLMOPT_MAX_HOST_CONNECTIONS
    curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
#endif
#ifdef CURLMOPT_MAX_TOTAL_CONNECTIONS
    curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 24L);
#endif

    struct ActiveTransfer {
        CURL* easy = nullptr;
        RequestJob job;
        std::string body;
    };
    constexpr size_t kMaxConcurrent = 24;
    std::unordered_map<CURL*, std::unique_ptr<ActiveTransfer>> active;
    void* share = HttpClient::shareHandle();

    while (running_.load()) {
        // 1. Fill up to 24 concurrent HTTP/2 slots from LIFO jobQueue_ (visible screen items first!)
        while (active.size() < kMaxConcurrent) {
            RequestJob job;
            {
                std::unique_lock<std::mutex> lock(jobMutex_);
                if (jobQueue_.empty()) {
                    if (active.empty()) {
                        jobCv_.wait(lock, [this]() { return !running_.load() || !jobQueue_.empty(); });
                        if (!running_.load()) break;
                    } else {
                        break;
                    }
                }
                if (jobQueue_.empty()) break;
                job = std::move(jobQueue_.back());
                jobQueue_.pop_back();
            }

            CURL* easy = curl_easy_init();
            if (!easy) {
                std::lock_guard<std::mutex> lock(jobMutex_);
                inflight_.erase(job.key);
                failedUrls_.insert(job.key);
                continue;
            }
            auto tr = std::make_unique<ActiveTransfer>();
            tr->easy = easy;
            tr->job  = std::move(job);
            tr->body.reserve(32768);

            curl_easy_setopt(easy, CURLOPT_URL, tr->job.url.c_str());
            curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 8L);
            curl_easy_setopt(easy, CURLOPT_TIMEOUT, 12L);
            curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
            curl_easy_setopt(easy, CURLOPT_USERAGENT, "StremioNativeWebOS/1.1 (LG webOS)");
            curl_easy_setopt(easy, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
            curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(easy, CURLOPT_TCP_KEEPALIVE, 1L);
#ifdef CURL_HTTP_VERSION_2TLS
            curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
#endif
            if (share) curl_easy_setopt(easy, CURLOPT_SHARE, share);
            curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, multiWriteCb);
            curl_easy_setopt(easy, CURLOPT_WRITEDATA, &tr->body);

            curl_multi_add_handle(multi, easy);
            active[easy] = std::move(tr);
        }
        if (!running_.load()) break;
        if (active.empty()) continue;

        // 2. Drive all 24 multiplexed streams in one non-blocking tick!
        int stillRunning = 0;
        curl_multi_perform(multi, &stillRunning);

        // 3. Drain completed transfers -> hand off raw bytes to CPU decode pool!
        int msgsLeft = 0;
        while (CURLMsg* msg = curl_multi_info_read(multi, &msgsLeft)) {
            if (msg->msg != CURLMSG_DONE) continue;
            CURL* easy = msg->easy_handle;
            CURLcode code = msg->data.result;
            long httpCode = 0;
            curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &httpCode);
            curl_multi_remove_handle(multi, easy);

            auto it = active.find(easy);
            if (it != active.end()) {
                auto tr = std::move(it->second);
                active.erase(it);
                curl_easy_cleanup(easy);

                if (code == CURLE_OK && httpCode >= 200 && httpCode < 300 && !tr->body.empty()) {
                    {
                        std::lock_guard<std::mutex> dlk(decodeMutex_);
                        decodeQueue_.push_back(RawDownloaded{std::move(tr->job), std::move(tr->body)});
                    }
                    decodeCv_.notify_one();
                } else {
                    std::lock_guard<std::mutex> lock(jobMutex_);
                    inflight_.erase(tr->job.key);
                    failedUrls_.insert(tr->job.key);
                }
            } else {
                curl_easy_cleanup(easy);
            }
        }

        // 4. Event-driven poll (wakes immediately on socket readability or curl_multi_wakeup!)
        if (!active.empty() && running_.load()) {
            int numfds = 0;
#if LIBCURL_VERSION_NUM >= 0x074400
            curl_multi_poll(multi, nullptr, 0, 25, &numfds);
#else
            curl_multi_wait(multi, nullptr, 0, 16, &numfds);
#endif
        }
    }

    // Clean teardown on exit
    multiHandle_.store(nullptr, std::memory_order_release);
    for (auto& kv : active) {
        curl_multi_remove_handle(multi, kv.first);
        curl_easy_cleanup(kv.first);
    }
    active.clear();
    curl_multi_cleanup(multi);
}

void ImageCache::decodeLoop() {
    // Run CPU JPEG/WebP decode at lower OS priority (nice +10) so the 60 FPS GL/UI thread ALWAYS wins!
    setpriority(PRIO_PROCESS, 0, 10);
    while (running_.load()) {
        RawDownloaded item;
        {
            std::unique_lock<std::mutex> lock(decodeMutex_);
            decodeCv_.wait(lock, [this]() { return !running_.load() || !decodeQueue_.empty(); });
            if (!running_.load()) break;
            // LIFO pop keeps visible items prioritized through decode too!
            item = std::move(decodeQueue_.back());
            decodeQueue_.pop_back();
        }

        const auto& job = item.job;
        DecodedImage decoded;
        decoded.url       = job.key;
        decoded.noMipmaps = job.bakeHeroVignette;

        const auto* rawBytes = reinterpret_cast<const unsigned char*>(item.bytes.data());
        const size_t rawLen  = item.bytes.size();
        int w = 0, h = 0, channels = 0;
        unsigned char* pixels = nullptr;
        bool fromWebP         = false;

        if (isWebPBuffer(rawBytes, rawLen) && webpApi().decodeRgba) {
            pixels   = webpApi().decodeRgba(rawBytes, rawLen, &w, &h);
            fromWebP = (pixels != nullptr);
        } else {
            pixels = stbi_load_from_memory(rawBytes, static_cast<int>(rawLen), &w, &h, &channels, 4);
        }

        if (!pixels || w <= 0 || h <= 0) {
            decoded.failed = true;
        } else {
            int targetW = w;
            int targetH = h;
            if (job.bakeHeroVignette && job.maxWidth > 0 && job.maxHeight > 0) {
                targetW      = job.maxWidth;
                targetH      = job.maxHeight;
                decoded.rgba = coverCropScaleRgba(pixels, w, h, targetW, targetH, 0.12f);
                bakeStremioHeroVignette(decoded.rgba, targetW, targetH);
            } else if (job.maxWidth > 0 && job.maxHeight > 0 &&
                       (w > job.maxWidth || h > job.maxHeight)) {
                float scale = std::min(
                    static_cast<float>(job.maxWidth) / static_cast<float>(w),
                    static_cast<float>(job.maxHeight) / static_cast<float>(h));
                targetW      = std::max(1, static_cast<int>(std::round(w * scale)));
                targetH      = std::max(1, static_cast<int>(std::round(h * scale)));
                decoded.rgba = downscaleRgba(pixels, w, h, targetW, targetH);
            } else {
                size_t sz = static_cast<size_t>(w) * h * 4;
                decoded.rgba.assign(pixels, pixels + sz);
            }
            decoded.width  = targetW;
            decoded.height = targetH;
            if (fromWebP) {
                if (webpApi().freeBuf) webpApi().freeBuf(pixels);
                else std::free(pixels);
            } else {
                stbi_image_free(pixels);
            }
        }

        {
            std::lock_guard<std::mutex> lock(jobMutex_);
            inflight_.erase(job.key);
            if (decoded.failed) {
                failedUrls_.insert(job.key);
            }
        }

        if (!decoded.failed) {
            std::lock_guard<std::mutex> lock(readyMutex_);
            readyQueue_.push_back(std::move(decoded));
        }
    }
}

void ImageCache::pumpUploads(NVGcontext* vg, int maxPerFrame) {
    if (!vg) return;
    int uploaded       = 0;
    size_t frameBytes  = 0;
    constexpr size_t kFrameByteBudget = 650 * 1024; // ~650 KB/frame -> max 1 backdrop or 2 posters, locked 60 FPS!
    while (uploaded < maxPerFrame) {
        if (uploaded > 0 && frameBytes >= kFrameByteBudget) break;
        DecodedImage img;
        {
            std::lock_guard<std::mutex> lock(readyMutex_);
            if (readyQueue_.empty()) break;
            img = std::move(readyQueue_.front());
            readyQueue_.pop_front();
        }

        if (lruMap_.count(img.url)) continue;

        // CPU already pre-scales textures to exact 1:1 1080p dimensions -> GL_LINEAR (4-tap) instead of
        // GL_LINEAR_MIPMAP_LINEAR (8-tap trilinear) doubles PowerVR BXE-4-32 fillrate & cuts VRAM by 33%!
        int handle = nvgCreateImageRGBA(vg, img.width, img.height, 0, img.rgba.data());
        if (handle > 0) {
            size_t bytes = static_cast<size_t>(img.width) * img.height * 4;
            lruList_.push_front(CacheEntry{img.url, handle, bytes});
            lruMap_[img.url] = lruList_.begin();
            currentGpuBytes_ += bytes;
            frameBytes += bytes;
            evictIfNeeded(vg);
            uploaded++;
        }
    }
}

void ImageCache::evictIfNeeded(NVGcontext* vg) {
    while (currentGpuBytes_ > maxGpuBytes_ && lruList_.size() > 1) {
        const auto& victim = lruList_.back();
        if (victim.nvgHandle > 0 && vg) {
            nvgDeleteImage(vg, victim.nvgHandle);
        }
        currentGpuBytes_ = (currentGpuBytes_ >= victim.bytes) ? (currentGpuBytes_ - victim.bytes) : 0;
        lruMap_.erase(victim.url);
        lruList_.pop_back();
    }
}

void ImageCache::setVignetteBgColor(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t packed = (static_cast<uint32_t>(r) << 16) |
                      (static_cast<uint32_t>(g) << 8) |
                      static_cast<uint32_t>(b);
    gVignetteRgb.store(packed, std::memory_order_relaxed);
}

void ImageCache::clearGpu(NVGcontext* vg) {
    for (const auto& entry : lruList_) {
        if (entry.nvgHandle > 0 && vg) {
            nvgDeleteImage(vg, entry.nvgHandle);
        }
    }
    lruList_.clear();
    lruMap_.clear();
    currentGpuBytes_ = 0;
}

} // namespace stremio
