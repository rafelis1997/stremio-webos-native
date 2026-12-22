#include "core/control_api.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/home_activity.hpp"
#include "ui/theme.hpp"

#include <borealis.hpp>
#include <borealis/core/video.hpp>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <libgen.h>
#include <limits.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {

std::mutex gLogMutex;

void appendLogLine(const std::string& line) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    std::ofstream ofs("/tmp/stremio_native.log", std::ios::app);
    if (ofs.is_open()) {
        ofs << line << "\n";
        ofs.flush();
    }
}

void crashSignalHandler(int sig) {
    FILE* f = std::fopen("/tmp/stremio_native.log", "a");
    if (f) {
        std::fprintf(f, "[FATAL] Caught signal %d\n", sig);
        std::fflush(f);
        std::fclose(f);
    }
    std::_Exit(128 + sig);
}

std::string resolveAppRoot() {
    char exePath[PATH_MAX] = {0};
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len <= 0) return ".";
    exePath[len] = '\0';

    char* binDir  = dirname(exePath);
    char* rootDir = dirname(binDir);
    if (rootDir && access((std::string(rootDir) + "/resources").c_str(), F_OK) == 0) {
        chdir(rootDir);
        return std::string(rootDir);
    }
    return ".";
}

// Resolve a persistent writable directory for stremio_session.json:
// Inside LG webOS jail, `/` (/var/palm/jail/<appId> on host) is owned by the jailed app UID
// and persists across BOTH TV reboots AND IPK upgrades!
std::string resolveWritableStorageDir(const std::string& appRoot) {
    // 1. Jail root persistent data dir (survives IPK reinstalls & reboots!)
    const char* jailData = "/stremio_data";
    mkdir(jailData, 0755);
    if (access(jailData, W_OK) == 0) {
        return std::string(jailData);
    }
    // 2. App root (when launched as root over SSH)
    if (access(appRoot.c_str(), W_OK) == 0) {
        return appRoot;
    }
    // 3. Fallback /tmp
    const char* tmpData = "/tmp/stremio_data";
    mkdir(tmpData, 0755);
    return std::string(tmpData);
}

} // namespace

int main(int argc, char* argv[]) {
    std::string launchPayload;
    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        launchPayload = argv[1];
    } else if (const char* envParams = std::getenv("APP_PARAMS")) {
        launchPayload = envParams;
    }

    std::signal(SIGSEGV, crashSignalHandler);
    std::signal(SIGABRT, crashSignalHandler);
    std::signal(SIGBUS, crashSignalHandler);
    std::signal(SIGFPE, crashSignalHandler);

    // Rotate previous log so a relaunch never wipes a crash log!
    std::rename("/tmp/stremio_native.log", "/tmp/stremio_prev.log");
    {
        std::ofstream ofs("/tmp/stremio_native.log", std::ios::trunc);
        ofs << "=== stremio-native boot ===\n";
    }

    // 1. Resolve app root (./resources) and persistent writable session storage
    std::string appRoot    = resolveAppRoot();
    std::string storageDir = resolveWritableStorageDir(appRoot);
    appendLogLine("appRoot=" + appRoot + " storageDir=" + storageDir);

    // 2. Init networking, settings, official Stremio i18n, session persistence, and image cache
    stremio::HttpClient::globalInit();
    stremio::AppSettings::instance().initStorage(storageDir);
    stremio::AppSettings::instance().load();
    auto cfg = stremio::AppSettings::instance().get();
    stremio::I18n::instance().init(appRoot + "/resources", cfg.uiLanguage);

    stremio::StremioClient::instance().initStorage(storageDir);
    bool hasSession = stremio::StremioClient::instance().loadSession();
    appendLogLine(std::string("loadSession=") + (hasSession ? "true" : "false"));
    // 1 curl_multi HTTP/2 network reactor (24 concurrent streams) + 1 low-priority CPU decode worker
    stremio::ImageCache::instance().start(1, 40 * 1024 * 1024);

    // 3. Configure Borealis for authentic dark Stremio TV 10-foot UI
    setenv("BOREALIS_THEME", "DARK", 1);
    brls::Logger::setLogLevel(brls::LogLevel::LOG_INFO);
    brls::Logger::setThreadSafeLogging(true);
    FILE* logFp = std::fopen("/tmp/stremio_native.log", "a");
    if (logFp) {
        std::setvbuf(logFp, nullptr, _IOLBF, 0);
        brls::Logger::setLogOutput(logFp);
    }

    brls::Application::ORIGINAL_WINDOW_WIDTH  = 1280;
    brls::Application::ORIGINAL_WINDOW_HEIGHT = 720;

    if (!brls::Application::init()) {
        brls::Logger::error("stremio: Failed to initialize Borealis");
        stremio::ImageCache::instance().stop();
        stremio::HttpClient::globalCleanup();
        return EXIT_FAILURE;
    }

    stremio::applyStremioTheme(cfg.theme);
    stremio::ImageCache::instance().setVignetteBgColor(
        static_cast<uint8_t>(stremio::colors::kBgDeep.r * 255.0f + 0.5f),
        static_cast<uint8_t>(stremio::colors::kBgDeep.g * 255.0f + 0.5f),
        static_cast<uint8_t>(stremio::colors::kBgDeep.b * 255.0f + 0.5f));

    brls::Application::createWindow("Stremio Native");
    // Keep EGL swapInterval=0 (webOS Wayland double-buffer swapInterval=1 drops to 40-48fps on handoff!)
    // and use Borealis's microsecond frame pacer to cap cleanly at rock-solid 60 FPS!
    brls::Application::setSwapInterval(0);
    brls::Application::setLimitedFPS(60);
    brls::Application::setFPSStatus(false);
    brls::Application::setGlobalQuit(false);

    brls::Application::pushActivity(new stremio::HomeActivity());

    // Start Local AI Control HTTP API (http://127.0.0.1:19870) + dispatch cold-start deeplink if provided!
    stremio::ControlApi::instance().start(19870);
    if (!launchPayload.empty()) {
        appendLogLine("launchPayload=" + launchPayload);
        std::thread([launchPayload]() {
            // Brief grace wait so HomeActivity & session are ready before routing deeplink
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            std::string msg;
            stremio::ControlApi::instance().handleLaunchPayload(launchPayload, &msg);
        }).detach();
    }

    while (brls::Application::mainLoop()) {
    }

    stremio::ControlApi::instance().stop();
    stremio::ImageCache::instance().stop();
    stremio::HttpClient::globalCleanup();
    return EXIT_SUCCESS;
}
