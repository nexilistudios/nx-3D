#ifndef NX3D_SERVER_BOT_BOT_CONTROLLER_HH
#define NX3D_SERVER_BOT_BOT_CONTROLLER_HH

#include <nexilis/server/room.hh>

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>

namespace nx3d::server::gamemode
{
class Authority;
class GameMode;
} // namespace nx3d::server::gamemode

namespace nx3d::server::bot
{

/// Server-side players that keep a room busy while people are in it.
///
/// Bots are ordinary room members without a connection: they pick a team,
/// spawn, move, and shoot through the same room handlers that client commands
/// use, so every gamemode rule applies to them unchanged. Movement heads for
/// spawn points in view, preferring those near enemies; combat aims at the
/// nearest visible enemy and chases it when it breaks line of sight.
class BotController
{
public:
    BotController(gamemode::GameMode& mode, gamemode::Authority& authority, bool shipment);

    /// Keep `count` bots in the room while it has people in it (limited by
    /// the room's capacity), remove them once it is empty, and run each bot.
    void update(nexilis::server::Room& room, float dt, std::size_t count);

    bool isBot(uint64_t playerId) const { return m_bots.contains(playerId); }

private:
    struct Bot
    {
        glm::vec3 goal{0.0f};
        bool hasGoal = false;
        glm::vec3 lastCheckPosition{0.0f};
        float stuckCheck = 0.0f;
        int stuckStreak = 0;
        float jumpTime = 0.0f;
        float sidestepTime = 0.0f;
        glm::vec3 sidestep{0.0f};
        uint64_t target = 0;
        glm::vec3 lastSeen{0.0f};
        float search = 0.0f;
        float reaction = 0.0f;
        float strafeTime = 0.0f;
        float strafeSign = 1.0f;
        float shotCooldown = 0.0f;
        int burst = 0;
        std::string weapon;
        bool alive = false;
    };

    void addBot(nexilis::server::Room& room);
    void removeBot(nexilis::server::Room& room, uint64_t botId);
    void think(nexilis::server::Room& room, uint64_t botId, Bot& bot, float dt);
    uint64_t findTarget(nexilis::server::Room& room, uint64_t botId, const glm::vec3& eye);
    bool isEnemy(nexilis::server::Room& room, uint64_t botId, uint64_t otherId) const;
    void pickGoal(nexilis::server::Room& room, uint64_t botId, Bot& bot, const glm::vec3& eye);
    bool exploreGoal(Bot& bot, const glm::vec3& eye);
    uint8_t chooseWeapon(nexilis::server::Room& room, uint64_t botId, Bot& bot);
    float random(float min, float max);

    gamemode::GameMode& m_mode;
    gamemode::Authority& m_authority;
    bool m_shipment;
    std::unordered_map<uint64_t, Bot> m_bots;
    std::size_t m_nextName = 0;
    std::mt19937 m_random{std::random_device{}()};
};

} // namespace nx3d::server::bot

#endif
