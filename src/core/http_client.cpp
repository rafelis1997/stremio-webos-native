#include "core/http_client.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace stremio {

namespace {

// Global CURLSH (shared DNS cache + TLS sessions + keep-alive connection pool across all threads!)
CURLSH* gCurlShare = nullptr;
std::mutex gShareMutexes[CURL_LOCK_DATA_LAST];

void shareLockCb(CURL*, curl_lock_data data, curl_lock_access, void*) {
    if (data >= 0 && data < CURL_LOCK_DATA_LAST) gShareMutexes[data].lock();
}

void shareUnlockCb(CURL*, curl_lock_data data, void*) {
    if (data >= 0 && data < CURL_LOCK_DATA_LAST) gShareMutexes[data].unlock();
}

// Persistent 4-thread API task pool (eliminates per-request pthread_create + keeps TLS sockets warm!)
std::mutex gPoolMtx;
std::condition_variable gPoolCv;
std::deque<std::function<void()>> gPoolQueue;
std::vector<std::thread> gPoolWorkers;
std::atomic<bool> gPoolRunning{false};

void poolWorkerLoop() {
    while (true) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(gPoolMtx);
            gPoolCv.wait(lk, []() { return !gPoolRunning.load() || !gPoolQueue.empty(); });
            if (!gPoolRunning.load() && gPoolQueue.empty()) return;
            fn = std::move(gPoolQueue.front());
            gPoolQueue.pop_front();
        }
        if (fn) {
            try { fn(); } catch (...) {}
        }
    }
}

size_t writeStringCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userp);
    out->append(static_cast<const char*>(contents), total);
    return total;
}

// Per-thread reusable CURL handle for HTTP keep-alive & TLS session reuse
CURL* threadCurlHandle() {
    thread_local struct Holder {
        CURL* handle = nullptr;
        Holder() { handle = curl_easy_init(); }
        ~Holder() {
            if (handle) curl_easy_cleanup(handle);
        }
    } holder;
    if (holder.handle) {
        curl_easy_reset(holder.handle);
    }
    return holder.handle;
}

void applyCommonOpts(CURL* curl, const std::string& url, int timeoutSec,
                     std::string* outBody, char* errBuf) {
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeoutSec));
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // gzip/deflate auto
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "StremioNativeWebOS/0.2 (LG webOS)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeStringCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, outBody);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errBuf);
    // webOS root CA bundle path
    curl_easy_setopt(curl, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
#ifdef CURL_HTTP_VERSION_2TLS
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
#endif
    if (gCurlShare) {
        curl_easy_setopt(curl, CURLOPT_SHARE, gCurlShare);
    }
}

} // namespace

void HttpClient::globalInit() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (!gCurlShare) {
        gCurlShare = curl_share_init();
        if (gCurlShare) {
            curl_share_setopt(gCurlShare, CURLSHOPT_LOCKFUNC, shareLockCb);
            curl_share_setopt(gCurlShare, CURLSHOPT_UNLOCKFUNC, shareUnlockCb);
            curl_share_setopt(gCurlShare, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
            curl_share_setopt(gCurlShare, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
            // Note: Do NOT share CURL_LOCK_DATA_CONNECT across CURLSH when curl_multi is active!
            // curl_multi owns its own lock-free HTTP/2 connection cache, and each pool thread reuses its thread_local CURL*.
        }
    }
    if (!gPoolRunning.exchange(true)) {
        gPoolWorkers.reserve(4);
        for (int i = 0; i < 4; ++i) {
            gPoolWorkers.emplace_back(poolWorkerLoop);
        }
    }
}

void HttpClient::globalCleanup() {
    if (gPoolRunning.exchange(false)) {
        gPoolCv.notify_all();
        for (auto& t : gPoolWorkers) {
            if (t.joinable()) t.join();
        }
        gPoolWorkers.clear();
    }
    if (gCurlShare) {
        curl_share_cleanup(gCurlShare);
        gCurlShare = nullptr;
    }
    curl_global_cleanup();
}

void* HttpClient::shareHandle() {
    return gCurlShare;
}

void HttpClient::postTask(std::function<void()> task) {
    if (!task) return;
    if (!gPoolRunning.load()) {
        std::thread(std::move(task)).detach();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(gPoolMtx);
        gPoolQueue.push_back(std::move(task));
    }
    gPoolCv.notify_one();
}

HttpResponse HttpClient::get(const std::string& url,
                             int timeoutSec,
                             const std::map<std::string, std::string>& headers) {
    HttpResponse res;
    CURL* curl = threadCurlHandle();
    if (!curl) {
        res.error = "curl_easy_init failed";
        return res;
    }

    char errBuf[CURL_ERROR_SIZE] = {0};
    applyCommonOpts(curl, url, timeoutSec, &res.body, errBuf);

    struct curl_slist* hdrs = nullptr;
    for (const auto& kv : headers) {
        std::string line = kv.first + ": " + kv.second;
        hdrs = curl_slist_append(hdrs, line.c_str());
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        res.error = errBuf[0] ? errBuf : curl_easy_strerror(code);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.statusCode);
    }

    if (hdrs) curl_slist_free_all(hdrs);
    return res;
}

HttpResponse HttpClient::postJson(const std::string& url,
                                  const std::string& jsonBody,
                                  int timeoutSec,
                                  const std::map<std::string, std::string>& headers) {
    HttpResponse res;
    CURL* curl = threadCurlHandle();
    if (!curl) {
        res.error = "curl_easy_init failed";
        return res;
    }

    char errBuf[CURL_ERROR_SIZE] = {0};
    applyCommonOpts(curl, url, timeoutSec, &res.body, errBuf);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonBody.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(jsonBody.size()));

    struct curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
    hdrs = curl_slist_append(hdrs, "Accept: application/json");
    for (const auto& kv : headers) {
        std::string line = kv.first + ": " + kv.second;
        hdrs = curl_slist_append(hdrs, line.c_str());
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        res.error = errBuf[0] ? errBuf : curl_easy_strerror(code);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.statusCode);
    }

    curl_slist_free_all(hdrs);
    return res;
}

std::string HttpClient::urlEncode(const std::string& value) {
    CURL* curl = threadCurlHandle();
    if (!curl) return value;
    char* esc = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
    if (!esc) return value;
    std::string out(esc);
    curl_free(esc);
    return out;
}

std::string HttpClient::computeOpenSubtitlesHash(const std::string& url,
                                                 const std::map<std::string, std::string>& headers,
                                                 int64_t* outTotalSize) {
    if (url.empty()) return "";
    CURL* curl = threadCurlHandle();
    if (!curl) return "";

    constexpr int64_t kChunk = 65536;
    std::string headBody;
    headBody.reserve(kChunk);
    int64_t totalSize = 0;

    auto hdrCb = [](char* buffer, size_t size, size_t nitems, void* userdata) -> size_t {
        size_t total = size * nitems;
        std::string line(buffer, total);
        // Case-insensitive match for "Content-Range: bytes 0-65535/754354461"
        std::string lo = line;
        for (char& c : lo) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (lo.rfind("content-range:", 0) == 0) {
            auto slash = line.find('/');
            if (slash != std::string::npos) {
                int64_t sz = std::strtoll(line.c_str() + slash + 1, nullptr, 10);
                if (sz > 0) *static_cast<int64_t*>(userdata) = sz;
            }
        }
        return total;
    };

    char errBuf[CURL_ERROR_SIZE] = {0};
    applyCommonOpts(curl, url, 5, &headBody, errBuf);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, nullptr); // raw bytes, no gzip!
    curl_easy_setopt(curl, CURLOPT_RANGE, "0-65535");
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, static_cast<size_t (*)(char*, size_t, size_t, void*)>(hdrCb));
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &totalSize);

    struct curl_slist* hdrs = nullptr;
    for (const auto& kv : headers) {
        std::string line = kv.first + ": " + kv.second;
        hdrs = curl_slist_append(hdrs, line.c_str());
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    CURLcode code = curl_easy_perform(curl);
    long status   = 0;
    char* effUrl  = nullptr;
    if (code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effUrl);
    }
    std::string resolvedUrl = (effUrl && effUrl[0]) ? effUrl : url;
    if (hdrs) curl_slist_free_all(hdrs);

    if (code != CURLE_OK || (status != 206 && status != 200) ||
        static_cast<int64_t>(headBody.size()) < kChunk || totalSize < kChunk * 2) {
        return "";
    }
    if (outTotalSize && totalSize > 0) *outTotalSize = totalSize;

    // Fetch last 64KB from the resolved CDN URL
    std::string tailBody;
    tailBody.reserve(kChunk);
    curl = threadCurlHandle();
    if (!curl) return "";
    applyCommonOpts(curl, resolvedUrl, 5, &tailBody, errBuf);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, nullptr);
    char rangeBuf[64];
    std::snprintf(rangeBuf, sizeof(rangeBuf), "%lld-%lld",
                  static_cast<long long>(totalSize - kChunk),
                  static_cast<long long>(totalSize - 1));
    curl_easy_setopt(curl, CURLOPT_RANGE, rangeBuf);

    hdrs = nullptr;
    for (const auto& kv : headers) {
        std::string line = kv.first + ": " + kv.second;
        hdrs = curl_slist_append(hdrs, line.c_str());
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    code = curl_easy_perform(curl);
    status = 0;
    if (code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    if (hdrs) curl_slist_free_all(hdrs);

    if (code != CURLE_OK || (status != 206 && status != 200) ||
        static_cast<int64_t>(tailBody.size()) < kChunk) {
        return "";
    }

    uint64_t hash = static_cast<uint64_t>(totalSize);
    auto addChunk = [&](const std::string& buf) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(buf.data());
        for (int64_t i = 0; i + 8 <= kChunk; i += 8) {
            uint64_t v = 0;
            std::memcpy(&v, p + i, 8); // ARMv7 little-endian matches OpenSubtitles spec!
            hash += v;
        }
    };
    addChunk(headBody);
    addChunk(tailBody);

    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return hex;
}

} // namespace stremio
