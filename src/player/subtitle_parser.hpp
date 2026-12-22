#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace stremio {

struct SubtitleCue {
    int64_t startMs = 0;
    int64_t endMs   = 0;
    std::string text; // multi-line UTF-8, HTML/ASS tags stripped
};

class SubtitleTrack {
public:
    void clear();
    bool parse(const std::string& rawData);

    bool empty() const { return cues_.empty(); }
    size_t size() const { return cues_.size(); }
    const std::vector<SubtitleCue>& cues() const { return cues_; }

    // Returns combined active subtitle text at `timeMs` (empty if none active)
    std::string textAt(int64_t timeMs) const;

private:
    std::vector<SubtitleCue> cues_;
};

// Pretty-print ISO-639-2/B language code (e.g. "pob" -> "Portuguese (BR)", "eng" -> "English")
std::string prettySubtitleLang(const std::string& code);

} // namespace stremio
