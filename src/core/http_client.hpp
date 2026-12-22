#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace stremio {

struct HttpResponse {
    long statusCode = 0;
    std::string body;
    std::string error;

    bool ok() const { return error.empty() && statusCode >= 200 && statusCode < 300; }
};

class HttpClient {
public:
    static void globalInit();
    static void globalCleanup();

    // Shared CURLSH* handle (DNS + TLS session + keep-alive connection pool across all threads & curl_multi!)
    static void* shareHandle();

    // Persistent lightweight worker pool (4 fixed threads with warm keep-alive TLS connections — zero pthread churn!)
    static void postTask(std::function<void()> task);

    static HttpResponse get(const std::string& url,
                            int timeoutSec = 12,
                            const std::map<std::string, std::string>& headers = {});

    static HttpResponse postJson(const std::string& url,
                                 const std::string& jsonBody,
                                 int timeoutSec = 15,
                                 const std::map<std::string, std::string>& headers = {});

    static std::string urlEncode(const std::string& value);

    // Compute exact OpenSubtitles 64-bit file hash via two fast 64KB HTTP Range requests
    static std::string computeOpenSubtitlesHash(const std::string& url,
                                                const std::map<std::string, std::string>& headers,
                                                int64_t* outTotalSize = nullptr);
};

} // namespace stremio
