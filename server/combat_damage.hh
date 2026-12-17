#ifndef NX3D_SERVER_COMBAT_DAMAGE_HH
#define NX3D_SERVER_COMBAT_DAMAGE_HH

#include <server/room_event.hh>
#include <shared/kill_feed.hh>

#include <nexilis/room_command_type.hh>
#include <nexilis/server/room.hh>

namespace nx3d::server
{
inline void broadcastKillFeed(nexilis::server::Room& room, const nexilis::server::User* killer,
                              const nexilis::server::User& victim, std::string_view weapon,
                              bool headshot = false)
{
    const kill_feed::Entry entry{killer ? killer->getId() : 0, victim.getId(),
                                 killer ? killer->getUsername() : std::string{},
                                 victim.getUsername(), std::string(weapon), headshot};
    room.broadcastToAll(roomEvent(room.getId(), kill_feed::kEvent, kill_feed::encode(entry)));
}

inline bool applyCombatDamage(nexilis::server::Room& room, nexilis::server::User* killer,
                              nexilis::server::User& victim, float damage,
                              std::string_view weapon, bool headshot = false)
{
    const auto victimId = victim.getId();
    const bool killed = room.damagePlayer(victimId, damage);
    const nexilis::nx_data data{
            static_cast<uint8_t>(nexilis::CommandType::room),
            static_cast<uint8_t>(nexilis::RoomCommandType::Root::player_3D),
            static_cast<uint8_t>(nexilis::RoomCommandType::PlayerType::shoot)};
    room.broadcastToAll(nexilis::server::Command::createRoomCommand(
            room.getId(), killer ? *killer : victim, data,
            {{"target_id", victimId}, {"damage", static_cast<double>(damage)},
             {"new_health", static_cast<double>(room.getPlayerHealth(victimId))}}, 0));
    if (killed)
        broadcastKillFeed(room, killer, victim, weapon, headshot);
    return killed;
}
} // namespace nx3d::server

#endif
