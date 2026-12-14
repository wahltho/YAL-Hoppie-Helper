#include "SiWeather.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using yal::WeatherCode;
using yal::WeatherKind;
using yal::WeatherResult;

std::size_t checks = 0;

void Check(bool condition, const std::string& label) {
    ++checks;
    if (!condition) throw std::runtime_error(label);
}

std::string Quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c < 0x20) {
            out += "\\u00";
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        } else out.push_back(static_cast<char>(c));
    }
    return out + '"';
}

std::string Body(std::string_view text, WeatherKind kind = WeatherKind::Atis) {
    return std::string("{\"") + (kind == WeatherKind::Metar ? "metar" : "atis") + "\":" + Quote(text) + "}";
}

std::string Mailbox(const std::string& packet) {
    return "{\"response\":" + Quote(packet) + "}";
}

// Independent consumer of the ASCII JSON wrapper, not a Hoppie frame parser.
std::string ReadMailbox(const std::string& wire) {
    const std::string prefix = "{\"response\":\"";
    Check(wire.compare(0, prefix.size(), prefix) == 0, "mailbox prefix");
    Check(wire.size() >= prefix.size() + 2 && wire.substr(wire.size() - 2) == "\"}", "mailbox suffix");
    std::string result;
    for (std::size_t i = prefix.size(); i < wire.size() - 2; ++i) {
        char c = wire[i];
        if (c == '\\') {
            ++i;
            Check(i < wire.size() - 2, "complete mailbox escape");
            c = wire[i];
            Check(c == '"' || c == '\\', "normalized packet needs only quote/backslash escapes");
        } else Check(c != '"', "no unescaped mailbox quote");
        result.push_back(c);
    }
    return result;
}

void CheckOutput(const WeatherResult& result) {
    if (result.code == WeatherCode::Invalid) {
        Check(result.packet.empty(), "invalid has no publishable packet");
        Check(result.error == "Invalid SI weather data" || result.error == "Invalid SI weather station" ||
              result.error == "SI weather station mismatch" || result.error == "SI weather report too large",
              "invalid has fixed sanitized diagnostic");
        return;
    }
    Check(result.error.empty(), "typed outcome has no error");
    Check(!result.packet.empty() && result.packet.size() <= 1536, "packet cap");
    Check(result.packet.front() != ' ' && result.packet.back() != ' ', "trimmed packet");
    Check(result.packet.find("  ") == std::string::npos, "collapsed whitespace");
    for (unsigned char c : result.packet) {
        Check(c >= 0x20 && c <= 0x7e && c != '@' && c != '$', "consumer ASCII packet");
    }
    const auto wire = Mailbox(result.packet);
    Check(wire.size() + 1 <= 2047, "mailbox plus NUL cap");
    const std::string dataRef = wire + std::string(1, '\0');
    Check(dataRef.find('\0') == wire.size(), "single terminal NUL");
    Check(ReadMailbox(std::string(dataRef.c_str())) == result.packet, "JSON response equals structured packet");
}

WeatherResult Decode(const std::string& body, WeatherKind kind = WeatherKind::Atis,
                     const std::string& station = "EDDF") {
    const auto result = yal::DecodeWeather(body, kind, station);
    CheckOutput(result);
    return result;
}

void Invalid(const std::string& body, const std::string& label,
             WeatherKind kind = WeatherKind::Atis, const std::string& station = "EDDF") {
    Check(Decode(body, kind, station).code == WeatherCode::Invalid, label);
}

void Report(const std::string& text, const std::string& expected,
            WeatherKind kind = WeatherKind::Atis) {
    const auto result = Decode(Body(text, kind), kind);
    Check(result.code == WeatherCode::Report, "report outcome");
    Check(result.packet == std::string("EDDF ") + (kind == WeatherKind::Metar ? "METAR" : "ATIS") +
                               " REPORT " + expected, "exact informational envelope");
}

void TestRequests() {
    const yal::WeatherRequest empty;
    Check(!empty.recognized && !empty.valid && empty.kind == WeatherKind::Metar && empty.station.empty(),
          "request defaults");
    const yal::WeatherResult invalid;
    Check(invalid.code == WeatherCode::Invalid && invalid.packet.empty() && invalid.error.empty(), "result defaults");
    const std::vector<std::string> valid = {
        "METAR EDDF", "VATATIS EDDF", "VATATIS EDDF_D", "VATATIS EDDF_A",
        "IVAOATIS EDDF", "IVAOATIS EDDF_GND", "IVAOATIS EDDF_APP", "IVAOATIS EDDF_TWR"
    };
    for (const auto& packet : valid) {
        for (const std::string& outside : {std::string(), std::string(" \t\r\n\v\f")}) {
            const auto result = yal::ParseWeatherRequest("SERVER", "inforeq", outside + packet + outside);
            Check(result.recognized && result.valid && result.station == "EDDF", "valid complete weather packet");
            Check(result.kind == (packet.substr(0, 5) == "METAR" ? WeatherKind::Metar : WeatherKind::Atis),
                  "request kind");
        }
    }
    for (const std::string& station : {std::string("AAAA"), std::string("ZZZZ")}) {
        Check(yal::ParseWeatherRequest("SERVER", "inforeq", "METAR " + station).valid, "ICAO letter limits");
    }
    const std::vector<std::string> bad = {
        "", "SIM EDDF", "TAF EDDF", "ATIS EDDF", "METAR", "METAR ", "METAR  EDDF",
        "METAR\tEDDF", "METAR\nEDDF", "metar EDDF", "METAR eddf", "METAR EDD", "METAR EDDFF",
        "METAR EDD1", "METAR ED-F", "METAR E_DF", "METAR EDDF_D", "METAR EDDF_GND",
        "METAR EDDF EXTRA", "METAR ED DF", "VATATIS EDDF_GND", "VATATIS EDDF_APP",
        "VATATIS EDDF_TWR", "VATATIS EDDF_DEP", "VATATIS EDDF_ARR", "VATATIS EDDF_d",
        "VATATIS EDDF_D_D", "VATATIS EDDF_", "IVAOATIS EDDF_D", "IVAOATIS EDDF_A",
        "IVAOATIS EDDF_GNDX", "IVAOATIS EDDF_GND_APP", "IVAOATIS EDDF_app",
        "METAR EDDF\nVATATIS EDDF", "ok {SERVER inforeq {METAR EDDF}}", "METAR \xc3\x89" "DDF",
        std::string("METAR EDDF\0", 11), "\xc2\xa0METAR EDDF", "METAR EDDF\xc2\xa0"
    };
    for (const auto& packet : bad) {
        const auto result = yal::ParseWeatherRequest("SERVER", "inforeq", packet);
        Check(result.recognized && !result.valid && result.station.empty(), "recognized unsupported request");
    }
    for (const std::string& to : {std::string("server"), std::string("SERVER "), std::string("EDDF"), std::string()}) {
        const auto result = yal::ParseWeatherRequest(to, "inforeq", "METAR EDDF");
        Check(!result.recognized && !result.valid, "non-SERVER untouched");
    }
    for (const std::string& type : {std::string("INFOREQ"), std::string(" inforeq"), std::string("cpdlc"), std::string()}) {
        const auto result = yal::ParseWeatherRequest("SERVER", type, "METAR EDDF");
        Check(!result.recognized && !result.valid, "non-inforeq untouched");
    }
}

void TestReportsAndNoData() {
    for (const std::string& metar : {
            std::string("EDDF 141200Z 24008KT 9999 BKN020 05/02 Q1013"),
            std::string("METAR EDDF 141200Z"), std::string("SPECI EDDF 141200Z"),
            std::string("METAR COR EDDF 141200Z"), std::string("SPECI COR EDDF 141200Z"),
            std::string("COR EDDF 141200Z"), std::string("EDDF")}) {
        Report(metar, metar, WeatherKind::Metar);
    }
    Report("EDDF ATIS INFORMATION A 05/02", "EDDF ATIS INFORMATION A 05/02");
    Report("KJFK ATIS TEXT", "KJFK ATIS TEXT"); // No invented ATIS station validation.
    const auto selected = Decode(R"({"metar":true,"atis":"ATIS A","taf":[null,{},1],"other":{"atis":"ignored"}})");
    Check(selected.packet == "EDDF ATIS REPORT ATIS A", "only requested field selected");
    Check(Decode(R"({"\u0061tis":"ATIS A"})").packet == "EDDF ATIS REPORT ATIS A", "escaped selected key");
    for (const auto kind : {WeatherKind::Metar, WeatherKind::Atis}) {
        const std::string key = kind == WeatherKind::Metar ? "metar" : "atis";
        for (const auto& body : std::vector<std::string>{
                "{}", "{\"" + key + "\":null}", Body("", kind), Body(" \t\r\n", kind),
                Body("@$\b\f\x7f\xc3\xa9", kind), "{\"other\":{\"" + key + "\":\"ignored\"}}"}) {
            const auto result = Decode(body, kind);
            Check(result.code == WeatherCode::NoData, "typed unavailable outcome");
            Check(result.packet == "EDDF " + std::string(kind == WeatherKind::Metar ? "METAR" : "ATIS") +
                                       " REPORT UNAVAILABLE", "unavailable envelope");
        }
        for (const std::string& value : {std::string("true"), std::string("false"), std::string("0"),
                                        std::string("[]"), std::string("{}"), std::string("[\"x\"]")}) {
            Invalid("{\"" + key + "\":" + value + "}", "wrong selected type", kind);
        }
    }
    for (const std::string& text : {std::string("EGLL 141200Z"), std::string("EDDFX"), std::string("METAR COR"),
                                    std::string("METAR SPECI EDDF"), std::string("eddf 141200Z"),
                                    std::string("ED\xc3\xa9" "DF 141200Z")}) {
        Invalid(Body(text, WeatherKind::Metar), "station mismatch", WeatherKind::Metar);
    }
    for (const std::string& station : {std::string(), std::string("eddF"), std::string("EDD1"),
                                       std::string("EDDFF"), std::string("EDDF\0", 5)}) {
        Invalid("{}", "invalid requested ICAO", WeatherKind::Atis, station);
    }
    Invalid("{}", "invalid kind", static_cast<WeatherKind>(99));
}

void TestStrictJson() {
    const std::vector<std::string> bad = {
        "", " ", "[]", "null", "true", "42", "\"text\"", "{", "}", "{}{}", "{} x",
        "{\"atis\":\"OK\"} trailing", "{\"atis\":\"OK\",}", "{atis:\"OK\"}", "{'atis':'OK'}",
        "{\"atis\" \"OK\"}", "{\"atis\":}", "{\"atis\":\"OK\" \"other\":0}", "{\"atis\":\"OK}",
        "{\"atis\":\"OK\"/*comment*/}", "{\"atis\":\"OK\",\"other\":[1,]}",
        "{\"atis\":\"OK\",\"other\":{\"x\":1,}}", "{\"atis\":\"OK\",\"other\":[,]}",
        "{\"atis\":\"OK\",\"other\":tru}", "{\"atis\":\"OK\",\"other\":Null}",
        "\xef\xbb\xbf{}", "\v{}", "{}\f", "{\"atis\":\"OK\"}\xc2\xa0"
    };
    for (const auto& body : bad) Invalid(body, "strict complete JSON grammar");
    Check(Decode(" \t\r\n{\"atis\":\"OK\"}\n\r\t ").code == WeatherCode::Report, "legal JSON whitespace");
    for (const std::string& number : {std::string("0"), std::string("-0"), std::string("12"),
                                      std::string("-10.25"), std::string("1e2"), std::string("1E-2"),
                                      std::string("0.1e+20"), std::string("1e999999999999999999")}) {
        Check(Decode("{\"atis\":\"OK\",\"x\":" + number + "}").code == WeatherCode::Report, "JSON number grammar");
    }
    for (const std::string& number : {std::string("+1"), std::string("01"), std::string("-01"),
                                      std::string(".1"), std::string("1."), std::string("-"),
                                      std::string("1e"), std::string("1e+"), std::string("1e-"),
                                      std::string("NaN"), std::string("Infinity"), std::string("0x10"),
                                      std::string("1 2")}) {
        Invalid("{\"atis\":\"OK\",\"x\":" + number + "}", "malformed unknown-field number");
    }
    for (const std::string& key : {std::string("metar"), std::string("atis"), std::string("taf"), std::string("unknown")}) {
        Invalid("{\"" + key + "\":null,\"" + key + "\":null}", "duplicate root key");
    }
    Invalid(R"({"atis":"OK","\u0061tis":"other"})", "escaped duplicate known key");
    Invalid(R"({"atis":"OK","x":{"k":0,"\u006b":1}})", "nested duplicate key");
    Check(Decode(R"({"atis":"OK","x":{"k":0},"y":{"k":1}})").code == WeatherCode::Report,
          "same key in separate objects");
    const auto full = Body("ATIS A");
    for (std::size_t size = 0; size < full.size(); ++size) Invalid(full.substr(0, size), "truncated document");
    Invalid(full + std::string(1, '\0'), "NUL after complete JSON");
    Invalid(Body(std::string("A\0B", 3)), "escaped NUL in selected field");
    Invalid(R"({"atis":"OK","other":"\u0000"})", "escaped NUL in unknown field");
    Invalid(R"({"atis":"OK","\u0000":0})", "escaped NUL in key");
    Invalid(std::string("{\"atis\":\"A") + '\0' + "B\"}", "raw NUL in selected field");
    for (char c = 1; c < 0x20; ++c) {
        Invalid(std::string("{\"atis\":\"A") + c + "B\"}", "unescaped JSON control");
    }
}

void TestUnicodeAndNormalization() {
    Report(" \r\nA\tB@C$D\bE\fF\x01" "G\x1f" "H\x7f" "I\xc3\xa9" "J\xf0\x9f\x98\x80" "K  ",
           "A B C D E F G H I J K");
    Report("A@$B", "A B");
    Report("EDDF@141200Z$05/02", "EDDF 141200Z 05/02", WeatherKind::Metar);
    const std::string printable = "!\"#%&'()*+,-./0123456789:;<=>?ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
    Report(printable, printable);
    for (unsigned c = 1; c < 0x20; ++c) Report(std::string("A") + static_cast<char>(c) + "B", "A B");
    Check(Decode(R"({"atis":"A\"B\\C\/D\bE\fF\nG\rH\tI\u004a"})").packet ==
          "EDDF ATIS REPORT A\"B\\C/D E F G H IJ", "all JSON string escapes");
    const std::vector<std::string> unicode = {
        "\xc2\x80", "\xdf\xbf", "\xe0\xa0\x80", "\xed\x9f\xbf", "\xee\x80\x80",
        "\xef\xbf\xbf", "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf"
    };
    for (const auto& cp : unicode) Report("A" + cp + "B", "A B");
    for (const std::string& escape : {
            std::string("\\u0080"), std::string("\\u07ff"), std::string("\\u0800"), std::string("\\ud7ff"),
            std::string("\\ue000"), std::string("\\uffff"), std::string("\\ud800\\udc00"),
            std::string("\\udbff\\udfff"), std::string("\\uD83D\\uDE00")}) {
        Check(Decode("{\"atis\":\"A" + escape + "B\"}").packet == "EDDF ATIS REPORT A B", "Unicode escape normalization");
    }
    const std::vector<std::string> badUtf8 = {
        "\x80", "\xbf", "\xc0\x80", "\xc1\xbf", "\xc2", "\xc2\x20", "\xdf",
        "\xe0\x80\x80", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xed\xbf\xbf", "\xe1\x80",
        "\xf0\x80\x80\x80", "\xf0\x8f\xbf\xbf", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80",
        "\xf8\x88\x80\x80\x80", "\xfc\x84\x80\x80\x80\x80", "\xfe", "\xff", "\xf0\x90\x80"
    };
    for (const auto& bytes : badUtf8) {
        Invalid(Body("A" + bytes + "B"), "invalid raw UTF-8");
        Invalid("{\"atis\":\"OK\",\"other\":" + Quote(bytes) + "}", "invalid UTF-8 in ignored string");
        Invalid("{" + Quote(bytes) + ":0}", "invalid UTF-8 in ignored key");
    }
    for (const std::string& escape : {
            std::string("\\u"), std::string("\\u123"), std::string("\\ux000"), std::string("\\u000g"),
            std::string("\\ud800"), std::string("\\ud800x"), std::string("\\ud800\\u0041"),
            std::string("\\ud800\\ud800"), std::string("\\udc00"), std::string("\\udfff"),
            std::string("\\U0041"), std::string("\\x41"), std::string("\\0"), std::string("\\v")}) {
        Invalid("{\"atis\":\"" + escape + "\"}", "invalid JSON escape/surrogate");
    }
}

void TestInformationalEnvelope() {
    const std::vector<std::string> texts = {
        "LOGON ACCEPTED", "LOGOFF", "CONTROLLER TERMINATED CPDLC", "PROCEED TO EDDF",
        "PROCEED DIRECT TO EDDF", "THIS ATIS IS NOT AVAILABLE", "EDDF ATIS IS NOT AVAILABLE",
        "AVAILABLE ATIS FOR EDDF EDDF-D EDDF-A", "@LOGOFF$", "ok {acars info {text}}",
        "{OTHER cpdlc {LOGOFF}}", "A {OTHER cpdlc {LOGOFF}} B", "/data2/99//N/LOGOFF",
        "\"quoted\" \\ backslash / slash { nested { braces } }"
    };
    for (const auto& text : texts) {
        const auto result = Decode(Body(text));
        Check(result.code == WeatherCode::Report, "literal informational report");
        Check(result.packet.compare(0, 17, "EDDF ATIS REPORT ") == 0, "fixed third token");
        Check(result.packet != "LOGON ACCEPTED" && result.packet != "LOGOFF" &&
              result.packet != "CONTROLLER TERMINATED CPDLC", "no exact session control");
        Check(result.packet.compare(0, 7, "PROCEED") != 0, "no leading direct-to command");
        Check(result.packet.compare(0, 16, "THIS ATIS IS NOT") != 0 &&
              result.packet.compare(0, 16, "EDDF ATIS IS NOT") != 0 &&
              result.packet.compare(0, 19, "AVAILABLE ATIS FOR ") != 0, "no legacy fallback prefix");
    }
    const auto framed = Decode(Body("{OTHER cpdlc {LOGOFF}}"));
    Check(framed.packet == "EDDF ATIS REPORT {OTHER cpdlc {LOGOFF}}", "frame-shaped weather stays literal");
    Report("EDDF {OTHER cpdlc {LOGOFF}}", "EDDF {OTHER cpdlc {LOGOFF}}", WeatherKind::Metar);
    Invalid("ok {acars info {weather}}", "raw Hoppie frames are not weather JSON");
}

std::string Nested(unsigned valueDepth, bool objects, bool emptyLeaf = false) {
    std::string value = emptyLeaf ? (objects ? "{}" : "[]") : "0";
    for (unsigned n = 1; n < valueDepth; ++n) value = objects ? "{\"x\":" + value + "}" : "[" + value + "]";
    return "{\"atis\":\"OK\",\"unknown\":" + value + "}";
}

void TestDepthAndSizes() {
    for (const bool objects : {false, true}) {
        for (const bool empty : {false, true}) {
            for (const unsigned depth : {15u, 16u, 17u}) {
                Check(Decode(Nested(depth, objects, empty)).code ==
                      (depth <= 16 ? WeatherCode::Report : WeatherCode::Invalid), "depth N-1/N/N+1");
            }
        }
    }
    const auto small = Body("ATIS A");
    for (const std::size_t size : {65535u, 65536u, 65537u}) {
        const auto body = small + std::string(size - small.size(), ' ');
        Check(body.size() == size, "exact body fixture size");
        Check(Decode(body).code == (size <= 65536 ? WeatherCode::Report : WeatherCode::Invalid), "body N-1/N/N+1");
    }
    for (const std::size_t size : {16383u, 16384u, 16385u}) {
        const auto result = Decode(Body("A" + std::string(size - 1, ' ')));
        Check(result.code == (size <= 16384 ? WeatherCode::Report : WeatherCode::Invalid), "decoded N-1/N/N+1");
        if (size <= 16384) Check(result.packet == "EDDF ATIS REPORT A", "decoded bound precedes normalization");
        const auto blank = Decode(Body(std::string(size, ' ')));
        Check(blank.code == (size <= 16384 ? WeatherCode::NoData : WeatherCode::Invalid), "blank also obeys decoded bound");
    }
    std::string unicodeText = "AB";
    for (unsigned i = 0; i < 8191; ++i) unicodeText += "\xc3\xa9";
    Check(unicodeText.size() == 16384 && Decode(Body(unicodeText)).code == WeatherCode::Report, "decoded counts UTF-8 bytes");
    Invalid(Body(unicodeText + "C"), "decoded UTF-8 byte limit overflow");
    const std::string escaped(16384, '\n');
    Check(Decode(Body(escaped)).code == WeatherCode::NoData, "decoded bound is not encoded JSON length");
    Check(Decode("{\"atis\":\"OK\",\"unknown\":" + Quote(std::string(20000, 'A')) + "}").code == WeatherCode::Report,
          "decoded cap applies only to selected text");
    for (const auto kind : {WeatherKind::Metar, WeatherKind::Atis}) {
        const std::string prefix = kind == WeatherKind::Metar ? "EDDF METAR REPORT " : "EDDF ATIS REPORT ";
        for (const std::size_t size : {1535u, 1536u, 1537u}) {
            std::string text(size - prefix.size(), 'A');
            if (kind == WeatherKind::Metar) text.replace(0, 5, "EDDF ");
            const auto result = Decode(Body(text, kind), kind);
            Check(result.code == (size <= 1536 ? WeatherCode::Report : WeatherCode::Invalid), "packet N-1/N/N+1");
            if (size <= 1536) Check(result.packet.size() == size, "packet not truncated");
        }
        for (const char escapedChar : {'"', '\\'}) {
            for (const std::size_t size : {2046u, 2047u, 2048u}) {
                const auto escapeCount = size - 1536 - (Mailbox("").size() + 1);
                std::string text(1536 - prefix.size(), 'A');
                const auto offset = kind == WeatherKind::Metar ? 5u : 0u;
                if (offset != 0) text.replace(0, offset, "EDDF ");
                text.replace(offset, escapeCount, std::string(escapeCount, escapedChar));
                Check((prefix + text).size() == 1536 && Mailbox(prefix + text).size() + 1 == size,
                      "independent exact wire fixture size including NUL");
                const auto result = Decode(Body(text, kind), kind);
                Check(result.code == (size <= 2047 ? WeatherCode::Report : WeatherCode::Invalid), "wire N-1/N/N+1");
                if (size <= 2047) Check(result.packet == prefix + text, "wire cap never truncates or double-escapes");
            }
        }
    }
}

void TestDeterministicMutations() {
    std::uint32_t random = 0x53495758;
    const auto next = [&random]() {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return random;
    };
    const std::string seed = R"({"atis":"ATIS A {OTHER cpdlc {LOGOFF}}","other":[null,true,false,-1.25e+2,{"x":"ok"}]})";
    for (unsigned n = 0; n < 4000; ++n) {
        auto body = seed;
        const auto index = static_cast<std::size_t>(next()) % body.size();
        switch (n % 4) {
            case 0: body[index] = static_cast<char>(next() & 255); break;
            case 1: body.erase(index, 1); break;
            case 2: body.insert(index, 1, static_cast<char>(next() & 255)); break;
            default: body.resize(index); break;
        }
        const auto result = Decode(body);
        if (result.code != WeatherCode::Invalid) {
            Check(result.packet.compare(0, 17, "EDDF ATIS REPORT ") == 0, "mutations cannot escape envelope");
        }
    }
}

} // namespace

int main() {
    try {
        TestRequests();
        TestReportsAndNoData();
        TestStrictJson();
        TestUnicodeAndNormalization();
        TestInformationalEnvelope();
        TestDepthAndSizes();
        TestDeterministicMutations();
        std::cout << "SiWeather: 7 test groups passed, " << checks << " checks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "SiWeather test failed after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
