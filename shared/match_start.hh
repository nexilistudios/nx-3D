#ifndef NX3D_SHARED_MATCH_START_HH
#define NX3D_SHARED_MATCH_START_HH

#include <charconv>
#include <string_view>

namespace nx3d::match_start
{
inline constexpr auto kEvent = "match_start";
inline constexpr int kMilliseconds = 5000;
inline constexpr float kSeconds = kMilliseconds / 1000.0f;

inline bool decode(std::string_view payload, int& milliseconds)
{
    int value = 0;
    const auto [end, error] = std::from_chars(payload.data(), payload.data() + payload.size(), value);
    if (error != std::errc{} || end != payload.data() + payload.size() ||
        value < 0 || value > kMilliseconds)
        return false;
    milliseconds = value;
    return true;
}
} // namespace nx3d::match_start

#endif
