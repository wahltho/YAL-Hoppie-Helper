#ifndef YAL_SI_WEATHER_H
#define YAL_SI_WEATHER_H

#include <string>

namespace yal {

enum class WeatherKind { Metar, Atis };

struct WeatherRequest {
    bool recognized = false;
    bool valid = false;
    WeatherKind kind = WeatherKind::Metar;
    std::string station;
};

WeatherRequest ParseWeatherRequest(const std::string& to, const std::string& type,
                                   const std::string& packet);

enum class WeatherCode { Report, NoData, Invalid };

struct WeatherResult {
    WeatherCode code = WeatherCode::Invalid;
    std::string packet;
    std::string error;
};

// Report and NoData contain a complete informational packet, never a Hoppie frame.
// Invalid contains only a fixed diagnostic and must not be published.
WeatherResult DecodeWeather(const std::string& body, WeatherKind kind,
                            const std::string& station);

} // namespace yal

#endif
