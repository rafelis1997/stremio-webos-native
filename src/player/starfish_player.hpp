#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace stremio {

struct AudioTrackInfo {
    int index = 0;
    std::string language;
    std::string codec;
    int channels = 0;
    std::string label;
};

struct EmbeddedSubTrack {
    int index = 0;
    std::string lang;
    std::string label;
};

struct EmbeddedSubCue {
    int trackIndex  = -1;
    int64_t startMs = 0;
    int64_t endMs   = 0;
    std::string text;
};

enum class PlaybackState {
    IDLE,
    LOADING,
    PLAYING,
    PAUSED,
    ENDED,
    ERROR,
};

struct PlayerSnapshot {
    PlaybackState state = PlaybackState::IDLE;
    bool buffering      = false;
    bool seeking        = false;
    bool hasRedirectedSubs = false;
    float loadProgress  = 0.0f; // 0.0 .. 1.0 real Starfish pipeline load & buffer progress!
    int64_t positionMs  = 0;
    int64_t durationMs  = 0;
    int videoWidth      = 0;
    int videoHeight     = 0;
    std::string videoCodec;
    std::string hdrType;
    std::string audioCodec;
    std::vector<AudioTrackInfo> audioTracks;
    int activeAudioTrack = 0;
    std::vector<EmbeddedSubTrack> embeddedSubs;
    int activeEmbeddedSub = -1;
    float playRate        = 1.0f;
    std::string videoScaleMode = "fit";
    std::string errorMessage;
};

// Native LG webOS 4K HDR / Dolby Vision Hardware Video Player
// Uses runtime dlopen("libplayerAPIs.so.1") StarfishMediaAPIs + SDL-webOS exported video plane!
class StarfishPlayer {
public:
    StarfishPlayer();
    ~StarfishPlayer();

    StarfishPlayer(const StarfishPlayer&)            = delete;
    StarfishPlayer& operator=(const StarfishPlayer&) = delete;

    // Must be called on the main SDL/Wayland thread (creates exported video window + starts hardware pipeline)
    bool open(const std::string& url,
              const std::map<std::string, std::string>& requestHeaders = {},
              int64_t startPositionMs = 0);

    // Must be called on the main SDL/Wayland thread
    void close();

    void play();
    void pause();
    void togglePlayPause();
    void seekTo(int64_t positionMs);
    void seekRelative(int64_t deltaMs);
    bool selectAudioTrack(int index);
    bool selectEmbeddedSubtitle(int index); // -1 disables embedded MKV subtitles
    bool setPlayRate(float rate);
    void setVideoScaleMode(const std::string& mode); // "fit", "crop", "stretch", "original"
    std::string embeddedSubTextAt(int64_t posMs) const;

    // Thread-safe snapshot of current playback state + playtime + tracks
    PlayerSnapshot snapshot();

private:
    static void staticCallback(int type, int64_t numValue, const char* strValue, void* data);
    void handleEvent(int type, int64_t numValue, const char* strValue);
    void parseSourceInfo(const char* jsonStr);
    void parseAudioTrackInfo(const char* jsonStr);
    void parseSubTrackInfo(const char* str);
    void parseSubtitleData(const char* str);
    void parseVideoInfo(const char* jsonStr);
    void parseAudioInfo(const char* jsonStr);

    void applyVideoWindowGeometry();
    void tryAutoSelectPreferredAudio();

    mutable std::mutex mutex_;
    void* starfishObj_  = nullptr;
    std::string windowId_;
    std::atomic<bool> active_{false};

    PlaybackState state_ = PlaybackState::IDLE;
    bool buffering_      = false;
    bool loadCompleted_  = false;
    bool seeking_        = false;
    bool hasRedirectedSubs_    = false;
    float loadProgress_        = 0.0f;
    int subLogCount_           = 0;
    int timeLogCount_          = 0;
    int64_t pendingSeekMs_  = 0;
    int64_t lastPositionMs_ = 0;
    int64_t durationMs_     = 0;

    int videoWidth_  = 0;
    int videoHeight_ = 0;
    std::string videoCodec_;
    std::string hdrType_;
    std::string audioCodec_;
    std::vector<AudioTrackInfo> audioTracks_;
    int activeAudioTrack_ = 0;
    std::vector<EmbeddedSubTrack> embeddedSubs_;
    std::vector<EmbeddedSubCue> embeddedCues_;
    int activeEmbeddedSub_ = -1;
    float playRate_        = 1.0f;
    std::string videoScaleMode_ = "fit";
    bool autoAudioApplied_ = false;
    std::string errorMessage_;
};

} // namespace stremio
