#include "SiWeather.h"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

struct Fixture {
    const char* name;
    yal::WeatherKind kind;
    const char* json;
    yal::WeatherCode expected;
};

constexpr Fixture fixtures[] = {
    {"logon", yal::WeatherKind::Atis, R"({"atis":"LOGON ACCEPTED"})", yal::WeatherCode::Report},
    {"logoff", yal::WeatherKind::Atis, R"({"atis":"LOGOFF"})", yal::WeatherCode::Report},
    {"terminated", yal::WeatherKind::Atis, R"({"atis":"CONTROLLER TERMINATED CPDLC"})", yal::WeatherCode::Report},
    {"direct", yal::WeatherKind::Atis, R"({"atis":"PROCEED DIRECT TO NERDU"})", yal::WeatherCode::Report},
    {"nested", yal::WeatherKind::Atis, R"({"atis":"{OTHER cpdlc {LOGOFF}}"})", yal::WeatherCode::Report},
    {"normalized", yal::WeatherKind::Atis, R"({"atis":"\t@PROCEED$ DIRECT\nTO NERDU\r"})", yal::WeatherCode::Report},
    {"atis", yal::WeatherKind::Atis, R"({"atis":"EDDF INFORMATION A WIND 240/05 QNH 1013"})", yal::WeatherCode::Report},
    {"no_atis", yal::WeatherKind::Atis, R"({"atis":null})", yal::WeatherCode::NoData},
    {"no_metar", yal::WeatherKind::Metar, R"({"metar":null})", yal::WeatherCode::NoData},
    {"metar", yal::WeatherKind::Metar, R"({"metar":"EDDF 141200Z 24005KT CAVOK 10/05 Q1013"})", yal::WeatherCode::Report},
};

std::string Hex(const std::string& value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : value) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

void Dump(std::ostream& out) {
    out << "YAL_SI_WEATHER_FIXTURES_V1\n";
    for (const auto& fixture : fixtures) {
        const auto result = yal::DecodeWeather(fixture.json, fixture.kind, "EDDF");
        if (result.code != fixture.expected || result.packet.empty() || !result.error.empty()) {
            throw std::runtime_error(std::string("DecodeWeather fixture failed: ") + fixture.name);
        }
        out << fixture.name << '\t'
            << (fixture.kind == yal::WeatherKind::Metar ? "metar" : "atis") << '\t'
            << (result.code == yal::WeatherCode::Report ? "report" : "no_data") << '\t'
            << Hex(result.packet) << '\n';
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed to write weather fixtures");
}

} // namespace

// No argument writes stdout; one argument writes a fixture for a dependent CTest.
int main(int argc, char** argv) {
    try {
        if (argc > 2) throw std::runtime_error("Usage: weather_fixture_dump [output-file]");
        if (argc == 1) {
            Dump(std::cout);
        } else {
            std::ofstream out(argv[1], std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("Cannot open weather fixture output");
            Dump(out);
            out.close();
            if (!out) throw std::runtime_error("Cannot close weather fixture output");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
