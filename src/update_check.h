// Reads GitHub's "latest release" answer for DualPane's updater.
//
// Plain C++ with no Windows headers, so it can be tested on any system.

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace update {

// A parsed JSON value. Strings are UTF-8.
struct Json {
    enum Kind { kNull, kBool, kNumber, kString, kArray, kObject };
    Kind kind = kNull;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    const Json* Find(const char* key) const {
        if (kind != kObject) {
            return nullptr;
        }
        for (const auto& member : members) {
            if (member.first == key) {
                return &member.second;
            }
        }
        return nullptr;
    }

    std::string StringAt(const char* key) const {
        const Json* value = Find(key);
        return value && value->kind == kString ? value->text : std::string();
    }

    double NumberAt(const char* key) const {
        const Json* value = Find(key);
        return value && value->kind == kNumber ? value->number : 0;
    }
};

class JsonParser {
   public:
    explicit JsonParser(const std::string& text) : s_(text) {}

    bool Parse(Json& out) {
        SkipSpace();
        if (!Value(out, 0)) {
            return false;
        }
        SkipSpace();
        return i_ == s_.size();
    }

   private:
    static constexpr int kMaxDepth = 64;

    void SkipSpace() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' ||
                                  s_[i_] == '\n' || s_[i_] == '\r')) {
            i_++;
        }
    }

    bool Literal(const char* word) {
        size_t length = std::char_traits<char>::length(word);
        if (s_.compare(i_, length, word) != 0) {
            return false;
        }
        i_ += length;
        return true;
    }

    static void AppendUtf8(std::string& out, uint32_t code) {
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }

    bool Hex4(uint32_t& value) {
        if (i_ + 4 > s_.size()) {
            return false;
        }
        value = 0;
        for (int k = 0; k < 4; k++) {
            char c = s_[i_++];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= c - '0';
            } else if (c >= 'a' && c <= 'f') {
                value |= c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                value |= c - 'A' + 10;
            } else {
                return false;
            }
        }
        return true;
    }

    bool String(std::string& out) {
        if (i_ >= s_.size() || s_[i_] != '"') {
            return false;
        }
        i_++;
        out.clear();
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size()) {
                return false;
            }
            char e = s_[i_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t code;
                    if (!Hex4(code)) {
                        return false;
                    }
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        uint32_t low;
                        if (i_ + 2 <= s_.size() && s_[i_] == '\\' &&
                            s_[i_ + 1] == 'u') {
                            i_ += 2;
                            if (!Hex4(low) || low < 0xDC00 || low > 0xDFFF) {
                                return false;
                            }
                            code = 0x10000 + ((code - 0xD800) << 10) +
                                   (low - 0xDC00);
                        } else {
                            code = 0xFFFD;
                        }
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        code = 0xFFFD;
                    }
                    AppendUtf8(out, code);
                    break;
                }
                default:
                    return false;
            }
        }
        return false;
    }

    bool Number(double& out) {
        size_t start = i_;
        if (i_ < s_.size() && s_[i_] == '-') {
            i_++;
        }
        while (i_ < s_.size() &&
               ((s_[i_] >= '0' && s_[i_] <= '9') || s_[i_] == '.' ||
                s_[i_] == 'e' || s_[i_] == 'E' || s_[i_] == '+' ||
                s_[i_] == '-')) {
            i_++;
        }
        if (i_ == start) {
            return false;
        }
        try {
            out = std::stod(s_.substr(start, i_ - start));
        } catch (...) {
            return false;
        }
        return true;
    }

    bool Value(Json& out, int depth) {
        if (depth > kMaxDepth || i_ >= s_.size()) {
            return false;
        }
        char c = s_[i_];
        if (c == '{') {
            out.kind = Json::kObject;
            i_++;
            SkipSpace();
            if (i_ < s_.size() && s_[i_] == '}') {
                i_++;
                return true;
            }
            while (true) {
                SkipSpace();
                std::pair<std::string, Json> member;
                if (!String(member.first)) {
                    return false;
                }
                SkipSpace();
                if (i_ >= s_.size() || s_[i_] != ':') {
                    return false;
                }
                i_++;
                SkipSpace();
                if (!Value(member.second, depth + 1)) {
                    return false;
                }
                out.members.push_back(std::move(member));
                SkipSpace();
                if (i_ < s_.size() && s_[i_] == ',') {
                    i_++;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == '}') {
                    i_++;
                    return true;
                }
                return false;
            }
        }
        if (c == '[') {
            out.kind = Json::kArray;
            i_++;
            SkipSpace();
            if (i_ < s_.size() && s_[i_] == ']') {
                i_++;
                return true;
            }
            while (true) {
                SkipSpace();
                Json item;
                if (!Value(item, depth + 1)) {
                    return false;
                }
                out.items.push_back(std::move(item));
                SkipSpace();
                if (i_ < s_.size() && s_[i_] == ',') {
                    i_++;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == ']') {
                    i_++;
                    return true;
                }
                return false;
            }
        }
        if (c == '"') {
            out.kind = Json::kString;
            return String(out.text);
        }
        if (c == 't' || c == 'f') {
            out.kind = Json::kBool;
            out.boolean = c == 't';
            return Literal(c == 't' ? "true" : "false");
        }
        if (c == 'n') {
            out.kind = Json::kNull;
            return Literal("null");
        }
        out.kind = Json::kNumber;
        return Number(out.number);
    }

    const std::string& s_;
    size_t i_ = 0;
};

// "v3.1.0" or "3.1" -> {3, 1, 0}. Returns false if it isn't a version.
inline bool ParseVersion(const std::string& text, std::vector<int>& parts) {
    parts.clear();
    size_t i = 0;
    if (i < text.size() && (text[i] == 'v' || text[i] == 'V')) {
        i++;
    }
    while (i < text.size()) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
        long value = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            value = value * 10 + (text[i] - '0');
            if (value > 1000000) {
                return false;
            }
            i++;
        }
        parts.push_back(static_cast<int>(value));
        if (i < text.size()) {
            if (text[i] != '.') {
                return false;  // "3.1.0-beta" and the like aren't offered
            }
            i++;
            if (i == text.size()) {
                return false;
            }
        }
    }
    return !parts.empty();
}

// Whether version a is older than version b ("3.0.0" < "3.1").
inline bool VersionLess(const std::string& a, const std::string& b) {
    std::vector<int> x;
    std::vector<int> y;
    if (!ParseVersion(a, x) || !ParseVersion(b, y)) {
        return false;
    }
    size_t count = x.size() > y.size() ? x.size() : y.size();
    for (size_t k = 0; k < count; k++) {
        int left = k < x.size() ? x[k] : 0;
        int right = k < y.size() ? y[k] : 0;
        if (left != right) {
            return left < right;
        }
    }
    return false;
}

// FFmpeg's version, as its Windows builds say it themselves:
// "n8.1.4-45-gf8dfad3613-20261224" is 8.1.4 with 45 later fixes, built on
// December 24, 2026.
struct FfmpegVersion {
    std::string text;    // All of it; empty if there's none
    std::string number;  // "8.1.4"
    std::string date;    // "2026-12-24"
    int day = 0;         // The same as a number of days
};

// Finds one in a text, such as what "ffmpeg -version" says. Builds from
// elsewhere say it differently, and aren't found.
inline FfmpegVersion FindFfmpegVersion(const std::string& text) {
    auto digit = [&](size_t i) {
        return i < text.size() && text[i] >= '0' && text[i] <= '9';
    };
    auto word = [&](size_t i) {
        return digit(i) ||
               (i < text.size() && ((text[i] >= 'a' && text[i] <= 'z') ||
                                    (text[i] >= 'A' && text[i] <= 'Z') ||
                                    text[i] == '-' || text[i] == '_' ||
                                    text[i] == '.'));
    };
    for (size_t start = 0; start < text.size(); start++) {
        if (text[start] != 'n' || !digit(start + 1) ||
            (start > 0 && word(start - 1))) {
            continue;
        }
        size_t end = start;
        while (word(end)) {
            end++;
        }
        size_t dash = text.find('-', start);
        size_t last = text.rfind('-', end - 1);
        if (dash == std::string::npos || dash >= end || end - last != 9) {
            continue;
        }
        FfmpegVersion found;
        found.text = text.substr(start, end - start);
        found.number = text.substr(start + 1, dash - start - 1);
        std::string date = text.substr(last + 1, 8);
        std::vector<int> parts;
        if (!ParseVersion(found.number, parts) ||
            date.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        int year = std::stoi(date.substr(0, 4));
        int month = std::stoi(date.substr(4, 2));
        int day = std::stoi(date.substr(6, 2));
        if (year < 2000 || month < 1 || month > 12 || day < 1 || day > 31) {
            continue;
        }
        found.date = date.substr(0, 4) + "-" + date.substr(4, 2) + "-" +
                     date.substr(6, 2);
        int y = month > 2 ? year : year - 1;
        int m = month > 2 ? month - 3 : month + 9;
        found.day = 365 * y + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + day;
        return found;
    }
    return {};
}

// Whether a copy of FFmpeg is worth replacing. There's a new build nearly
// every day, and it's a large download, so another build of the same version
// only counts if it's a month newer.
inline bool FfmpegOutdated(const std::string& mine, const std::string& theirs) {
    FfmpegVersion a = FindFfmpegVersion(mine);
    FfmpegVersion b = FindFfmpegVersion(theirs);
    if (a.text.empty() || b.text.empty()) {
        return false;
    }
    if (VersionLess(a.number, b.number)) {
        return true;
    }
    return !VersionLess(b.number, a.number) && b.day - a.day >= 30;
}

struct ReleaseInfo {
    std::string tag;       // "v3.1.0"
    std::string version;   // "3.1.0"
    std::string name;      // "DualPane 3.1"
    std::string pageUrl;   // The release's page on GitHub
    std::string notes;     // Markdown
    std::string exeUrl;    // Download link for DualPane.exe, if attached
    int64_t exeSize = 0;
    std::string exeSha256; // Lowercase hex, if GitHub gave one
    std::string ffmpegUrl;     // ffmpeg.exe, for converting sound and video
    int64_t ffmpegSize = 0;
    std::string ffmpegSha256;
    std::string ffmpegVersion;  // From the file's label on the release
};

// Reads GitHub's /releases/latest answer. Returns false if it isn't a usable
// release.
inline bool ParseLatestRelease(const std::string& body, ReleaseInfo& out) {
    Json root;
    if (!JsonParser(body).Parse(root) || root.kind != Json::kObject) {
        return false;
    }
    const Json* draft = root.Find("draft");
    const Json* prerelease = root.Find("prerelease");
    if ((draft && draft->kind == Json::kBool && draft->boolean) ||
        (prerelease && prerelease->kind == Json::kBool && prerelease->boolean)) {
        return false;
    }
    out = ReleaseInfo();
    out.tag = root.StringAt("tag_name");
    std::vector<int> parts;
    if (!ParseVersion(out.tag, parts)) {
        return false;
    }
    out.version = out.tag[0] == 'v' || out.tag[0] == 'V' ? out.tag.substr(1)
                                                         : out.tag;
    out.name = root.StringAt("name");
    out.pageUrl = root.StringAt("html_url");
    out.notes = root.StringAt("body");

    const Json* assets = root.Find("assets");
    if (assets && assets->kind == Json::kArray) {
        for (const Json& asset : assets->items) {
            std::string name = asset.StringAt("name");
            std::string lower;
            for (char c : name) {
                lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
            }
            std::string* url = nullptr;
            int64_t* size = nullptr;
            std::string* sha256 = nullptr;
            if (lower == "dualpane.exe") {
                url = &out.exeUrl;
                size = &out.exeSize;
                sha256 = &out.exeSha256;
            } else if (lower == "ffmpeg.exe") {
                url = &out.ffmpegUrl;
                size = &out.ffmpegSize;
                sha256 = &out.ffmpegSha256;
                out.ffmpegVersion =
                    FindFfmpegVersion(asset.StringAt("label")).text;
            } else {
                continue;
            }
            *url = asset.StringAt("browser_download_url");
            *size = static_cast<int64_t>(asset.NumberAt("size"));
            sha256->clear();
            std::string digest = asset.StringAt("digest");
            if (digest.rfind("sha256:", 0) == 0) {
                for (char c : digest.substr(7)) {
                    *sha256 +=
                        (c >= 'A' && c <= 'F') ? static_cast<char>(c + 32) : c;
                }
            }
        }
    }
    // Only downloads from GitHub itself are used.
    if (out.exeUrl.rfind("https://github.com/", 0) != 0) {
        out.exeUrl.clear();
    }
    if (out.ffmpegUrl.rfind("https://github.com/", 0) != 0) {
        out.ffmpegUrl.clear();
    }
    return true;
}

}  // namespace update
