#ifndef NX3D_SHARED_KILL_FEED_HH
#define NX3D_SHARED_KILL_FEED_HH

#include <boost/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace nx3d::kill_feed
{
inline constexpr std::string_view kEvent = "kill_feed";

struct Entry
{
    uint64_t killerId = 0;
    uint64_t victimId = 0;
    std::string killer;
    std::string victim;
    std::string weapon;
    bool headshot = false;
};

inline std::string encode(const Entry& entry)
{
    return boost::json::serialize(boost::json::object{
            {"killer_id", entry.killerId}, {"victim_id", entry.victimId},
            {"killer", entry.killer}, {"victim", entry.victim},
            {"weapon", entry.weapon}, {"headshot", entry.headshot}});
}

inline bool decode(std::string_view payload, Entry& entry)
{
    boost::system::error_code error;
    const auto value = boost::json::parse(payload, error);
    if (error || !value.is_object())
        return false;
    const auto& object = value.as_object();
    const auto* killerId = object.if_contains("killer_id");
    const auto* victimId = object.if_contains("victim_id");
    const auto* killer = object.if_contains("killer");
    const auto* victim = object.if_contains("victim");
    const auto* weapon = object.if_contains("weapon");
    const auto* headshot = object.if_contains("headshot");
    if (!killerId || !victimId || !killer || !killer->is_string() ||
        !victim || !victim->is_string() || !weapon || !weapon->is_string() ||
        !headshot || !headshot->is_bool())
        return false;

    const auto attacker = killerId->to_number<uint64_t>(error);
    if (error)
        return false;
    const auto target = victimId->to_number<uint64_t>(error);
    if (error || target == 0)
        return false;
    entry = {attacker, target, std::string(killer->as_string()), std::string(victim->as_string()),
             std::string(weapon->as_string()), headshot->as_bool()};
    return true;
}
} // namespace nx3d::kill_feed

#endif
