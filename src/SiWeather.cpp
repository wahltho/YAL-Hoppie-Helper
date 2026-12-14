#include "SiWeather.h"

#include <cstdint>
#include <set>
#include <string_view>
#include <utility>

namespace yal {
namespace {

constexpr std::size_t kMaxBody = 65536;
constexpr std::size_t kMaxDecodedText = 16384;
constexpr std::size_t kMaxPacket = 1536;
constexpr std::size_t kMaxMailboxWithNul = 2047;
constexpr unsigned kMaxDepth = 16;

bool IsAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

std::string_view Trim(std::string_view text) {
    while (!text.empty() && IsAsciiSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && IsAsciiSpace(text.back())) text.remove_suffix(1);
    return text;
}

bool IsStation(std::string_view station) {
    if (station.size() != 4) return false;
    for (char c : station) {
        if (c < 'A' || c > 'Z') return false;
    }
    return true;
}

enum class ValueType { Other, Null, String };

class Decoder {
public:
    explicit Decoder(std::string_view input) : input_(input) {}

    bool Decode(WeatherKind kind) {
        if (input_.size() > kMaxBody || !Take('{')) return false;
        if (!Object(0, true, kind)) return false;
        Space();
        return pos_ == input_.size();
    }

    bool selected = false;
    ValueType selectedType = ValueType::Other;
    std::string selectedText;

private:
    std::string_view input_;
    std::size_t pos_ = 0;

    void Space() {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c != ' ' && c != '\n' && c != '\r' && c != '\t') break;
            ++pos_;
        }
    }

    bool Take(char c) {
        Space();
        if (pos_ == input_.size() || input_[pos_] != c) return false;
        ++pos_;
        return true;
    }

    bool Literal(std::string_view word) {
        if (input_.substr(pos_, word.size()) != word) return false;
        pos_ += word.size();
        return true;
    }

    bool Hex4(std::uint32_t& value) {
        value = 0;
        for (unsigned n = 0; n < 4; ++n) {
            if (pos_ == input_.size()) return false;
            const char c = input_[pos_++];
            unsigned digit;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A') + 10;
            else return false;
            value = value * 16 + digit;
        }
        return true;
    }

    static void AppendUnicode(std::uint32_t cp, std::string& out) {
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 63)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (cp & 63)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 63)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (cp & 63)));
        }
    }

    bool String(std::string& out) {
        if (!Take('"')) return false;
        out.clear();
        while (pos_ < input_.size()) {
            const auto start = pos_;
            const auto c = static_cast<unsigned char>(input_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c == '\\') {
                if (pos_ == input_.size()) return false;
                switch (input_[pos_++]) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        std::uint32_t cp = 0;
                        if (!Hex4(cp) || cp == 0) return false;
                        if (cp >= 0xd800 && cp <= 0xdbff) {
                            if (input_.substr(pos_, 2) != "\\u") return false;
                            pos_ += 2;
                            std::uint32_t low = 0;
                            if (!Hex4(low) || low < 0xdc00 || low > 0xdfff) return false;
                            cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                        } else if (cp >= 0xdc00 && cp <= 0xdfff) return false;
                        AppendUnicode(cp, out);
                        break;
                    }
                    default: return false;
                }
            } else if (c < 0x80) out.push_back(static_cast<char>(c));
            else {
                unsigned count;
                std::uint32_t cp;
                std::uint32_t minimum;
                if (c >= 0xc2 && c <= 0xdf) { count = 1; cp = c & 31; minimum = 0x80; }
                else if (c >= 0xe0 && c <= 0xef) { count = 2; cp = c & 15; minimum = 0x800; }
                else if (c >= 0xf0 && c <= 0xf4) { count = 3; cp = c & 7; minimum = 0x10000; }
                else return false;
                for (unsigned n = 0; n < count; ++n) {
                    if (pos_ == input_.size()) return false;
                    const auto next = static_cast<unsigned char>(input_[pos_++]);
                    if ((next & 0xc0) != 0x80) return false;
                    cp = (cp << 6) | (next & 63);
                }
                if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
                out.append(input_.substr(start, pos_ - start));
            }
        }
        return false;
    }

    bool Number() {
        if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
        if (pos_ == input_.size()) return false;
        if (input_[pos_] == '0') ++pos_;
        else {
            if (input_[pos_] < '1' || input_[pos_] > '9') return false;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            const auto start = ++pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (start == pos_) return false;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            const auto start = pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (start == pos_) return false;
        }
        return true;
    }

    bool Object(unsigned depth, bool root, WeatherKind kind) {
        if (Take('}')) return true;
        std::set<std::string> keys;
        for (;;) {
            std::string key, text;
            ValueType type = ValueType::Other;
            if (!String(key) || !keys.insert(key).second || !Take(':') ||
                !Value(depth + 1, type, text)) return false;
            if (root && key == (kind == WeatherKind::Metar ? "metar" : "atis")) {
                selected = true;
                selectedType = type;
                selectedText = std::move(text);
            }
            if (Take('}')) return true;
            if (!Take(',')) return false;
        }
    }

    bool Value(unsigned depth, ValueType& type, std::string& text) {
        // Match the reference decoder: root object at 0, child values at 1..16.
        if (depth > kMaxDepth) return false;
        Space();
        if (pos_ == input_.size()) return false;
        type = ValueType::Other;
        const char c = input_[pos_];
        if (c == '"') { type = ValueType::String; return String(text); }
        if (c == 'n') { type = ValueType::Null; return Literal("null"); }
        if (c == 't') return Literal("true");
        if (c == 'f') return Literal("false");
        if (c == '{') {
            ++pos_;
            return Object(depth, false, WeatherKind::Metar);
        }
        if (c == '[') {
            ++pos_;
            if (Take(']')) return true;
            for (;;) {
                std::string ignored;
                ValueType unused = ValueType::Other;
                if (!Value(depth + 1, unused, ignored)) return false;
                if (Take(']')) return true;
                if (!Take(',')) return false;
            }
        }
        return Number();
    }
};

std::string Normalize(std::string_view text) {
    std::string result;
    bool separator = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c <= 0x20 || c == 0x7f || c == '@' || c == '$' || c >= 0x80) {
            // UTF-8 is already validated. Replace a whole codepoint, not its bytes.
            if (c >= 0xf0) i += 3;
            else if (c >= 0xe0) i += 2;
            else if (c >= 0xc0) i += 1;
            separator = !result.empty();
        } else {
            if (separator) result.push_back(' ');
            separator = false;
            result.push_back(static_cast<char>(c));
        }
    }
    return result;
}

bool MatchesMetarStation(std::string_view text, std::string_view station) {
    const auto token = [&text]() {
        const auto end = text.find(' ');
        const auto word = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        return word;
    };
    auto word = token();
    if (word == "METAR" || word == "SPECI") word = token();
    if (word == "COR") word = token();
    return word == station;
}

bool FitsMailbox(std::string_view packet) {
    // Exactly {"response":"<escaped packet>"} plus the DataRef terminator.
    std::size_t size = std::string_view("{\"response\":\"\"}").size() + 1;
    for (char c : packet) {
        size += (c == '"' || c == '\\') ? 2 : 1;
        if (size > kMaxMailboxWithNul) return false;
    }
    return true;
}

} // namespace

WeatherRequest ParseWeatherRequest(const std::string& to, const std::string& type,
                                   const std::string& packet) {
    WeatherRequest result;
    if (to != "SERVER" || type != "inforeq") return result;
    result.recognized = true;
    const auto text = Trim(packet);
    const auto split = text.find(' ');
    if (split == std::string_view::npos) return result;
    const auto command = text.substr(0, split);
    const auto argument = text.substr(split + 1);
    if (command == "VATATIS" || command == "IVAOATIS") result.kind = WeatherKind::Atis;
    else if (command != "METAR") return result;
    if (argument.size() < 4 || !IsStation(argument.substr(0, 4))) return result;
    const auto suffix = argument.substr(4);
    if (command == "METAR" && !suffix.empty()) return result;
    if (command == "VATATIS" && !suffix.empty() && suffix != "_D" && suffix != "_A") return result;
    if (command == "IVAOATIS" && !suffix.empty() && suffix != "_GND" &&
        suffix != "_APP" && suffix != "_TWR") return result;
    result.valid = true;
    result.station = std::string(argument.substr(0, 4));
    return result;
}

WeatherResult DecodeWeather(const std::string& body, WeatherKind kind,
                            const std::string& station) {
    WeatherResult result;
    result.error = "Invalid SI weather data";
    if (!IsStation(station)) { result.error = "Invalid SI weather station"; return result; }
    if (kind != WeatherKind::Metar && kind != WeatherKind::Atis) return result;
    Decoder decoder(body);
    if (!decoder.Decode(kind)) return result;
    if (decoder.selected && decoder.selectedType != ValueType::Null &&
        decoder.selectedType != ValueType::String) return result;
    if (decoder.selectedText.size() > kMaxDecodedText) {
        result.error = "SI weather report too large";
        return result;
    }
    const auto text = Normalize(decoder.selectedText);
    const bool noData = !decoder.selected || decoder.selectedType == ValueType::Null || text.empty();
    if (!noData && kind == WeatherKind::Metar && !MatchesMetarStation(text, station)) {
        result.error = "SI weather station mismatch";
        return result;
    }
    const auto packet = station + (kind == WeatherKind::Metar ? " METAR REPORT " : " ATIS REPORT ") +
                        (noData ? "UNAVAILABLE" : text);
    if (packet.size() > kMaxPacket || !FitsMailbox(packet)) {
        result.error = "SI weather report too large";
        return result;
    }
    result.code = noData ? WeatherCode::NoData : WeatherCode::Report;
    result.packet = packet;
    result.error.clear();
    return result;
}

} // namespace yal
