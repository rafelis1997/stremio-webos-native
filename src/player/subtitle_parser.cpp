#include "player/subtitle_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace stremio {

namespace {

// Check if byte sequence is valid UTF-8
bool isValidUtf8(const std::string& s) {
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(s.data());
    size_t len                 = s.size();
    size_t i                   = 0;
    while (i < len) {
        unsigned char c = bytes[i];
        if (c <= 0x7F) {
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < len && (bytes[i + 1] & 0xC0) == 0x80) {
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < len &&
                   (bytes[i + 1] & 0xC0) == 0x80 && (bytes[i + 2] & 0xC0) == 0x80) {
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < len &&
                   (bytes[i + 1] & 0xC0) == 0x80 && (bytes[i + 2] & 0xC0) == 0x80 &&
                   (bytes[i + 3] & 0xC0) == 0x80) {
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

// Convert ISO-8859-1 / Windows-1252 Portuguese .srt subtitles cleanly to UTF-8
std::string latin1ToUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size() + s.size() / 8);
    for (unsigned char c : s) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else {
            // Common Windows-1252 punctuation
            if (c == 0x93 || c == 0x94) {
                out.push_back('"');
            } else if (c == 0x91 || c == 0x92) {
                out.push_back('\'');
            } else if (c == 0x96 || c == 0x97) {
                out.push_back('-');
            } else if (c == 0x85) {
                out += "...";
            } else {
                out.push_back(static_cast<char>(0xC0 | (c >> 6)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
        }
    }
    return out;
}

std::string stripTagsAndTrim(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool inAngle = false;
    bool inBrace = false;

    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '<') {
            inAngle = true;
            continue;
        }
        if (c == '>' && inAngle) {
            inAngle = false;
            continue;
        }
        if (c == '{' && i + 1 < in.size() && in[i + 1] == '\\') {
            inBrace = true;
            continue;
        }
        if (c == '}' && inBrace) {
            inBrace = false;
            continue;
        }
        if (!inAngle && !inBrace) {
            out.push_back(c);
        }
    }

    // Minimal HTML entity decode
    auto replaceAll = [&](const char* from, const char* to) {
        size_t pos = 0;
        size_t flen = std::strlen(from);
        size_t tlen = std::strlen(to);
        while ((pos = out.find(from, pos)) != std::string::npos) {
            out.replace(pos, flen, to);
            pos += tlen;
        }
    };
    replaceAll("&amp;", "&");
    replaceAll("&quot;", "\"");
    replaceAll("&apos;", "'");
    replaceAll("&#39;", "'");
    replaceAll("&lt;", "<");
    replaceAll("&gt;", ">");
    replaceAll("&nbsp;", " ");

    // Trim leading/trailing whitespace & blank lines
    size_t start = 0;
    while (start < out.size() && (out[start] == ' ' || out[start] == '\t' || out[start] == '\r' || out[start] == '\n')) {
        start++;
    }
    size_t end = out.size();
    while (end > start && (out[end - 1] == ' ' || out[end - 1] == '\t' || out[end - 1] == '\r' || out[end - 1] == '\n')) {
        end--;
    }
    return out.substr(start, end - start);
}

// Parse "HH:MM:SS,mmm", "HH:MM:SS.mmm", or "MM:SS.mmm" into milliseconds
bool parseTimestampMs(const std::string& token, int64_t& outMs) {
    int h = 0, m = 0, s = 0, ms = 0;
    // Count colons
    int colons = 0;
    for (char c : token) {
        if (c == ':') colons++;
    }
    std::string norm = token;
    std::replace(norm.begin(), norm.end(), ',', '.');

    if (colons == 2) {
        if (std::sscanf(norm.c_str(), "%d:%d:%d.%d", &h, &m, &s, &ms) >= 3) {
            // Normalize fractional digits (e.g. .5 -> 500ms, .50 -> 500ms)
            auto dot = norm.find('.');
            if (dot != std::string::npos) {
                std::string frac;
                for (size_t i = dot + 1; i < norm.size() && std::isdigit(static_cast<unsigned char>(norm[i])); ++i) {
                    if (frac.size() < 3) frac.push_back(norm[i]);
                }
                while (frac.size() < 3) frac.push_back('0');
                ms = std::stoi(frac);
            }
            outMs = ((static_cast<int64_t>(h) * 3600 + m * 60 + s) * 1000) + ms;
            return true;
        }
    } else if (colons == 1) {
        if (std::sscanf(norm.c_str(), "%d:%d.%d", &m, &s, &ms) >= 2) {
            auto dot = norm.find('.');
            if (dot != std::string::npos) {
                std::string frac;
                for (size_t i = dot + 1; i < norm.size() && std::isdigit(static_cast<unsigned char>(norm[i])); ++i) {
                    if (frac.size() < 3) frac.push_back(norm[i]);
                }
                while (frac.size() < 3) frac.push_back('0');
                ms = std::stoi(frac);
            }
            outMs = ((static_cast<int64_t>(m) * 60 + s) * 1000) + ms;
            return true;
        }
    }
    return false;
}

} // namespace

void SubtitleTrack::clear() {
    cues_.clear();
}

bool SubtitleTrack::parse(const std::string& rawData) {
    cues_.clear();
    if (rawData.empty()) return false;

    std::string data = rawData;
    // Strip UTF-8 BOM if present
    if (data.size() >= 3 &&
        static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB &&
        static_cast<unsigned char>(data[2]) == 0xBF) {
        data.erase(0, 3);
    }
    if (!isValidUtf8(data)) {
        data = latin1ToUtf8(data);
    }

    // Split into lines (strip \r)
    std::vector<std::string> lines;
    std::istringstream iss(data);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }

    size_t i = 0;
    while (i < lines.size()) {
        auto arrow = lines[i].find("-->");
        if (arrow == std::string::npos) {
            i++;
            continue;
        }

        std::string left  = lines[i].substr(0, arrow);
        std::string right = lines[i].substr(arrow + 3);
        // Trim left & take first whitespace token of right (ignore WebVTT cue settings!)
        auto trimTok = [](const std::string& s) {
            size_t a = 0;
            while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) a++;
            size_t b = a;
            while (b < s.size() && !std::isspace(static_cast<unsigned char>(s[b]))) b++;
            return s.substr(a, b - a);
        };

        int64_t startMs = 0, endMs = 0;
        if (!parseTimestampMs(trimTok(left), startMs) || !parseTimestampMs(trimTok(right), endMs)) {
            i++;
            continue;
        }

        i++;
        std::string text;
        while (i < lines.size() && !lines[i].empty()) {
            if (!text.empty()) text.push_back('\n');
            text += lines[i];
            i++;
        }

        std::string cleaned = stripTagsAndTrim(text);
        if (!cleaned.empty() && endMs > startMs) {
            cues_.push_back(SubtitleCue{startMs, endMs, std::move(cleaned)});
        }
    }

    std::sort(cues_.begin(), cues_.end(), [](const SubtitleCue& a, const SubtitleCue& b) {
        return a.startMs < b.startMs;
    });

    return !cues_.empty();
}

std::string SubtitleTrack::textAt(int64_t timeMs) const {
    if (cues_.empty() || timeMs < 0) return "";

    // Find first cue whose startMs > timeMs, then scan backwards slightly for overlapping cues
    auto it = std::upper_bound(cues_.begin(), cues_.end(), timeMs,
                               [](int64_t t, const SubtitleCue& c) { return t < c.startMs; });

    std::string combined;
    size_t idx = static_cast<size_t>(it - cues_.begin());
    size_t lo  = (idx > 6) ? (idx - 6) : 0;
    for (size_t k = lo; k < idx; ++k) {
        if (timeMs >= cues_[k].startMs && timeMs <= cues_[k].endMs) {
            if (!combined.empty()) combined.push_back('\n');
            combined += cues_[k].text;
        }
    }
    return combined;
}

std::string prettySubtitleLang(const std::string& code) {
    std::string lo = code;
    for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lo == "pob" || lo == "pt-br" || lo == "pt_br" || lo == "pb" || lo == "ptb") return "Portuguese (Brazil)";
    if (lo == "por" || lo == "pt" || lo == "pt-pt") return "Portuguese";
    if (lo == "eng" || lo == "en" || lo == "en-us" || lo == "en-gb") return "English";
    if (lo == "spa" || lo == "es" || lo == "es-es") return "Spanish";
    if (lo == "spl" || lo == "es-la" || lo == "es-mx" || lo == "es-419") return "Spanish (Latin America)";
    if (lo == "fre" || lo == "fra" || lo == "fr") return "French";
    if (lo == "ger" || lo == "deu" || lo == "de") return "German";
    if (lo == "ita" || lo == "it") return "Italian";
    if (lo == "jpn" || lo == "ja") return "Japanese";
    if (lo == "kor" || lo == "ko") return "Korean";
    if (lo == "rus" || lo == "ru") return "Russian";
    if (lo == "pol" || lo == "pl") return "Polish";
    if (lo == "dut" || lo == "nld" || lo == "nl") return "Dutch";
    if (lo == "tur" || lo == "tr") return "Turkish";
    if (lo == "ara" || lo == "ar") return "Arabic";
    if (lo == "heb" || lo == "he" || lo == "iw") return "Hebrew";
    if (lo == "hin" || lo == "hi") return "Hindi";
    if (lo == "chi" || lo == "zho" || lo == "zh" || lo == "zhs" || lo == "zh-cn") return "Chinese (Simplified)";
    if (lo == "zht" || lo == "zh-tw" || lo == "zh-hk") return "Chinese (Traditional)";
    if (lo == "swe" || lo == "sv") return "Swedish";
    if (lo == "nor" || lo == "nob" || lo == "nb" || lo == "nn" || lo == "no") return "Norwegian";
    if (lo == "dan" || lo == "da") return "Danish";
    if (lo == "fin" || lo == "fi") return "Finnish";
    if (lo == "cze" || lo == "ces" || lo == "cs") return "Czech";
    if (lo == "hun" || lo == "hu") return "Hungarian";
    if (lo == "rum" || lo == "ron" || lo == "ro") return "Romanian";
    if (lo == "gre" || lo == "ell" || lo == "el") return "Greek";
    if (lo == "ukr" || lo == "uk") return "Ukrainian";
    if (lo == "tha" || lo == "th") return "Thai";
    if (lo == "vie" || lo == "vi") return "Vietnamese";
    if (lo == "ind" || lo == "id") return "Indonesian";
    if (lo == "may" || lo == "msa" || lo == "ms") return "Malay";
    if (lo == "bul" || lo == "bg") return "Bulgarian";
    if (lo == "hrv" || lo == "hr") return "Croatian";
    if (lo == "srp" || lo == "scc" || lo == "sr") return "Serbian";
    if (lo == "bos" || lo == "bs") return "Bosnian";
    if (lo == "slo" || lo == "slk" || lo == "sk") return "Slovak";
    if (lo == "slv" || lo == "sl") return "Slovenian";
    if (lo == "est" || lo == "et") return "Estonian";
    if (lo == "lit" || lo == "lt") return "Lithuanian";
    if (lo == "lav" || lo == "lv") return "Latvian";
    if (lo == "cat" || lo == "ca") return "Catalan";
    if (lo == "per" || lo == "fas" || lo == "fa") return "Persian";
    if (lo == "ice" || lo == "isl" || lo == "is") return "Icelandic";
    if (lo == "alb" || lo == "sqi" || lo == "sq") return "Albanian";
    if (lo == "mac" || lo == "mkd" || lo == "mk") return "Macedonian";
    if (lo == "fil" || lo == "tgl" || lo == "tl") return "Filipino";
    if (lo == "ben" || lo == "bn") return "Bengali";
    if (lo == "tam" || lo == "ta") return "Tamil";
    if (lo == "tel" || lo == "te") return "Telugu";
    if (lo == "urd" || lo == "ur") return "Urdu";
    if (lo == "baq" || lo == "eus" || lo == "eu") return "Basque";
    if (lo == "glg" || lo == "gl") return "Galician";
    if (lo == "afr" || lo == "af") return "Afrikaans";
    if (lo == "bel" || lo == "be") return "Belarusian";
    if (lo == "geo" || lo == "kat" || lo == "ka") return "Georgian";
    if (lo == "arm" || lo == "hye" || lo == "hy") return "Armenian";
    if (lo == "aze" || lo == "az") return "Azerbaijani";
    if (lo == "kaz" || lo == "kk") return "Kazakh";
    if (lo == "mon" || lo == "mn") return "Mongolian";
    if (lo == "nep" || lo == "ne") return "Nepali";
    if (lo == "sin" || lo == "si") return "Sinhala";
    if (lo == "swa" || lo == "sw") return "Swahili";
    if (lo == "mal" || lo == "ml") return "Malayalam";
    if (lo == "kan" || lo == "kn") return "Kannada";
    if (lo == "mar" || lo == "mr") return "Marathi";
    if (lo == "und" || lo.empty()) return "Unknown";
    std::string up = code;
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return up;
}

} // namespace stremio
