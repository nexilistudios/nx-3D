#include <server/bot/bot_controller.hh>

#include <server/gamemode/authority.hh>
#include <server/gamemode/game_mode.hh>
#include <shared/economy.hh>
#include <shared/nx_objects.hh>
#include <shared/player_rules.hh>

#include <nexilis/command_type.hh>
#include <nexilis/room_command_type.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/server/command/command.hh>
#include <nexilis/util.hh>

#include <boost/json/value.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <vector>

namespace nx3d::server::bot
{

namespace
{
using nexilis::server::ClientStorage;
using nexilis::server::Command;

constexpr std::array<const char*, 15> kNames{{
        "Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel",
        "India", "Juliett", "Kilo", "Lima", "Mike", "November", "Oscar"}};
// Weapons a bot tries to buy after spawning; the economy decides what it can afford.
constexpr std::array<const char*, 6> kPurchases{{"ak47", "m16", "mp5", "shotgun", "awp", "m60"}};

/// Seconds between target searches; each one casts a ray per candidate.
constexpr float kSearchInterval = 0.15f;
constexpr float kSightRange = 4000.0f;
/// Enemies this close are noticed even behind the bot.
constexpr float kHearingRange = 350.0f;
/// Cosine of half the field of view used to notice new enemies.
constexpr float kViewCosine = 0.2f;
/// Aim below the eye at the torso.
constexpr float kTorsoOffset = 18.0f;
constexpr float kMeleeRange = 80.0f;
/// Deepest drop a bot walks off.
constexpr float kMaxDrop = 150.0f;

glm::vec3 positionOf(nexilis::server::User& user)
{
    const auto position = user.getObject3D().getPosition();
    return {position.x, position.y, position.z};
}

float yawFor(const glm::vec3& direction)
{
    // Matches the client's yaw: atan2(-front.x, -front.z).
    return std::atan2(-direction.x, -direction.z);
}

glm::vec3 flat(const glm::vec3& v)
{
    const glm::vec3 result(v.x, 0.0f, v.z);
    const float length = glm::length(result);
    return length > 0.001f ? result / length : glm::vec3(0.0f);
}

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
}

void broadcastMembership(nexilis::server::Room& room, nexilis::server::User& user,
                         nexilis::RoomCommandType::Management action,
                         const Command::ClientMsgType& params)
{
    const nexilis::nx_data data{
            static_cast<uint8_t>(nexilis::CommandType::room),
            static_cast<uint8_t>(nexilis::RoomCommandType::Root::management),
            static_cast<uint8_t>(action)};
    room.broadcastToAll(Command::createRoomCommand(room.getId(), user, data, params, 0));
}
} // namespace

BotController::BotController(gamemode::GameMode& mode, gamemode::Authority& authority,
                             bool shipment)
    : m_mode(mode), m_authority(authority), m_shipment(shipment)
{
}

void BotController::update(nexilis::server::Room& room, float dt, std::size_t count)
{
    const auto clients = room.getClients();
    std::erase_if(m_bots, [&](const auto& entry)
                  { return std::find(clients.begin(), clients.end(), entry.first) == clients.end(); });
    const auto humans = static_cast<std::size_t>(std::count_if(
            clients.begin(), clients.end(), [this](uint64_t id) { return !isBot(id); }));
    // Wait for someone to pick a side so bots can balance the teams around them.
    const bool humanPlaying = std::any_of(clients.begin(), clients.end(), [&](uint64_t id)
                                          { return !isBot(id) && !room.getPlayerTeam(id).empty(); });
    const bool ready = humanPlaying || m_mode.type() == nx3d::GameMode::gungame;
    const std::size_t capacity = room.getMaxSize() > humans ? room.getMaxSize() - humans : 0;
    const std::size_t wanted = humans == 0 ? 0 : ready ? std::min(count, capacity) : m_bots.size();

    while (m_bots.size() < wanted)
    {
        const auto before = m_bots.size();
        addBot(room);
        if (m_bots.size() == before)
            break;
    }
    while (m_bots.size() > wanted)
        removeBot(room, m_bots.begin()->first);

    for (auto& [id, bot] : m_bots)
        think(room, id, bot, dt);
}

void BotController::addBot(nexilis::server::Room& room)
{
    const auto id = nexilis::Util::getRandomUint64();
    const std::string name = std::string("Bot ") + kNames[m_nextName++ % kNames.size()];
    auto user = std::make_shared<nexilis::server::User>(id, "bot");
    user->setUsername(name);
    // Bots have no connection; drop everything the room sends them.
    user->setBoostTCPSend([](const nexilis::nx_data&) {});
    if (!ClientStorage::add(user))
        return;
    room.addAdmittedUser(id);
    {
        std::lock_guard lock(user->roomTransitionMutex());
        if (!room.tryJoinRoom(id))
        {
            ClientStorage::remove(id);
            return;
        }
        user->setRoomId(room.getId());
    }
    m_bots.emplace(id, Bot{});
    broadcastMembership(room, *user, nexilis::RoomCommandType::Management::join,
                        {{"username", boost::json::value(name)}});

    // Gun Game assigns its own cosmetic teams.
    if (m_mode.type() == nx3d::GameMode::gungame)
        return;
    std::size_t terrorists = 0, counterTerrorists = 0;
    for (auto member : room.getClients())
    {
        const auto team = room.getPlayerTeam(member);
        terrorists += team == "Terrorist";
        counterTerrorists += team == "Counter Terrorist";
    }
    const bool terrorist = terrorists == counterTerrorists ? random(0.0f, 1.0f) < 0.5f
                                                           : terrorists < counterTerrorists;
    if (room.trySelectTeam(id, terrorist ? "Terrorist" : "Counter Terrorist"))
        room.broadcastToAll(Command::createRoomLeaderboardCommand(
                room.getId(), *user, Command::playerStatsEntries(room, {id}), 0));
}

void BotController::removeBot(nexilis::server::Room& room, uint64_t botId)
{
    m_bots.erase(botId);
    room.leaveRoom(botId);
    if (auto user = ClientStorage::getClientById(botId))
    {
        user->setRoomId(0);
        broadcastMembership(room, *user, nexilis::RoomCommandType::Management::leave, {});
    }
    ClientStorage::remove(botId);
}

void BotController::think(nexilis::server::Room& room, uint64_t botId, Bot& bot, float dt)
{
    auto user = ClientStorage::getClientById(botId);
    if (!user)
        return;
    if (room.getPlayerTeam(botId).empty() || room.getPlayerHealth(botId) <= 0.0f)
    {
        bot.alive = false;
        bot.target = 0;
        return;
    }
    const glm::vec3 eye = positionOf(*user);
    if (!bot.alive)
    {
        bot = Bot{};
        bot.alive = true;
        bot.lastCheckPosition = eye;
        // Try one purchase per life; the economy rejects what is unaffordable.
        if (m_mode.weaponForSlot(botId, 1).empty())
        {
            const auto* object = nx3d::findNXObject(
                    kPurchases[static_cast<std::size_t>(random(0.0f, kPurchases.size() - 0.01f))]);
            if (object && object->buyAction)
                room.onPlayerAction(botId, object->buyAction);
        }
    }

    const uint8_t slot = chooseWeapon(room, botId, bot);
    bot.search -= dt;
    bot.strafeTime -= dt;
    bot.shotCooldown -= dt;
    if (bot.search <= 0.0f)
    {
        bot.search = kSearchInterval;
        const uint64_t target = findTarget(room, botId, eye);
        if (target != bot.target)
        {
            bot.target = target;
            bot.reaction = random(0.35f, 0.7f);
            bot.burst = 0;
        }
    }

    glm::vec3 move(0.0f);
    float yaw = user->getObject3D().getYaw();
    auto target = bot.target ? ClientStorage::getClientById(bot.target) : nullptr;
    if (target && room.getPlayerHealth(bot.target) > 0.0f)
    {
        bot.lastSeen = positionOf(*target);
        const glm::vec3 aimPoint = positionOf(*target) - glm::vec3(0.0f, kTorsoOffset, 0.0f);
        const glm::vec3 toTarget = aimPoint - eye;
        const float distance = glm::length(toTarget);
        const glm::vec3 facing = toTarget / std::max(distance, 0.001f);
        const glm::vec3 forward = flat(toTarget);
        yaw = yawFor(facing);

        const bool melee = bot.weapon == "knife";
        if (melee)
            move = forward;
        else
        {
            if (bot.strafeTime <= 0.0f)
            {
                bot.strafeSign = random(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
                bot.strafeTime = random(0.4f, 1.2f);
            }
            move = glm::vec3(-forward.z, 0.0f, forward.x) * bot.strafeSign;
            if (distance > 1400.0f)
                move += forward;
        }

        bot.reaction -= dt;
        if (slot && bot.reaction <= 0.0f && bot.shotCooldown <= 0.0f &&
            (!melee || distance < kMeleeRange))
        {
            if (m_authority.magazine(botId, slot, bot.weapon) == 0)
            {
                room.resolveShot(botId, {facing.x, facing.y, facing.z}, slot, 1);
                bot.shotCooldown = 0.5f;
            }
            else
            {
                // Aim gets worse through a burst and at long range.
                const float spread = 0.012f + 0.006f * static_cast<float>(std::min(bot.burst, 6)) +
                                     (distance > 1500.0f ? 0.006f : 0.0f);
                const glm::vec3 aim = glm::normalize(
                        facing + glm::vec3(random(-spread, spread), random(-spread, spread),
                                           random(-spread, spread)));
                room.resolveShot(botId, {aim.x, aim.y, aim.z}, slot, 0);
                const auto* object = nx3d::findNXObject(bot.weapon);
                const float interval = object && object->combat.roundsPerMinute > 0.0f
                                               ? 60.0f / object->combat.roundsPerMinute : 0.5f;
                if (++bot.burst >= 6)
                {
                    bot.burst = 0;
                    bot.shotCooldown = interval + random(0.25f, 0.5f);
                }
                else
                    bot.shotCooldown = std::max(interval, 0.11f) + random(0.0f, 0.05f);
            }
        }
    }
    else
    {
        if (bot.target)
        {
            // Lost sight: go to where the enemy was last seen.
            bot.goal = bot.lastSeen;
            bot.hasGoal = true;
        }
        bot.target = 0;
        bot.burst = 0;
        // Top up between fights.
        const int loaded = slot ? m_authority.magazine(botId, slot, bot.weapon) : -1;
        const auto* object = nx3d::findNXObject(bot.weapon);
        if (loaded >= 0 && object && loaded < object->combat.magazineSize / 2 &&
            bot.shotCooldown <= 0.0f)
        {
            room.resolveShot(botId, {0.0f, 0.0f, -1.0f}, slot, 1);
            bot.shotCooldown = 1.0f;
        }
        if (!bot.hasGoal || flatDistance(eye, bot.goal) < 120.0f)
            pickGoal(room, botId, bot, eye);
        move = flat(bot.goal - eye);
        if (glm::length(move) > 0.0f)
            yaw = yawFor(move);
    }

    // Walls and props block straight-line movement. When the bot has barely
    // moved, hop and sidestep, then head somewhere else.
    if (bot.sidestepTime > 0.0f)
    {
        move = bot.sidestep;
        bot.sidestepTime -= dt;
    }
    bot.stuckCheck += dt;
    if (bot.stuckCheck >= 0.5f)
    {
        const bool stuck = glm::length(move) > 0.1f && flatDistance(eye, bot.lastCheckPosition) < 20.0f;
        bot.stuckStreak = stuck ? bot.stuckStreak + 1 : 0;
        if (stuck)
        {
            const float angle = random(0.0f, 6.2831853f);
            bot.sidestep = {std::cos(angle), 0.0f, std::sin(angle)};
            bot.sidestepTime = 0.6f;
            bot.jumpTime = 0.3f;
            bot.hasGoal = false;
        }
        bot.stuckCheck = 0.0f;
        bot.lastCheckPosition = eye;
    }

    // Do not walk off ledges into pits; turn back and go elsewhere.
    if (glm::length(move) > 0.1f)
    {
        const glm::vec3 ahead = eye + flat(move) * 40.0f;
        const float feet = eye.y - nx3d::kStandingEyeHeight;
        if (m_authority.lineOfSight(ahead, glm::vec3(ahead.x, feet - kMaxDrop, ahead.z)))
        {
            move = -flat(move);
            bot.hasGoal = false;
            bot.sidestepTime = 0.0f;
        }
    }

    uint8_t flags = 0;
    if (bot.jumpTime > 0.0f)
    {
        flags |= nx3d::kMoveJump;
        bot.jumpTime -= dt;
    }
    if (glm::length(move) > 1.0f)
        move = glm::normalize(move);
    room.onMovementInput(botId, {move.x, static_cast<float>(flags), move.z}, yaw);
}

uint64_t BotController::findTarget(nexilis::server::Room& room, uint64_t botId,
                                   const glm::vec3& eye)
{
    const float yaw = ClientStorage::getClientById(botId)->getObject3D().getYaw();
    const glm::vec3 forward(-std::sin(yaw), 0.0f, -std::cos(yaw));
    const auto current = m_bots.at(botId).target;
    uint64_t best = 0;
    float bestDistance = kSightRange;
    for (auto id : room.getClients())
    {
        if (id == botId || room.getPlayerHealth(id) <= 0.0f || !isEnemy(room, botId, id) ||
            !room.canDamage(botId, id))
            continue;
        auto other = ClientStorage::getClientById(id);
        if (!other)
            continue;
        const glm::vec3 position = positionOf(*other);
        const float distance = glm::distance(eye, position);
        if (distance >= bestDistance)
            continue;
        // Keep tracking the current target; otherwise notice what is in front.
        if (id != current && distance > kHearingRange &&
            glm::dot(flat(position - eye), forward) < kViewCosine)
            continue;
        if (!m_authority.lineOfSight(eye, position - glm::vec3(0.0f, kTorsoOffset, 0.0f)))
            continue;
        best = id;
        bestDistance = distance;
    }
    return best;
}

bool BotController::isEnemy(nexilis::server::Room& room, uint64_t botId, uint64_t otherId) const
{
    if (m_mode.type() == nx3d::GameMode::gungame)
        return true;
    const auto team = room.getPlayerTeam(botId);
    const auto other = room.getPlayerTeam(otherId);
    return !team.empty() && !other.empty() && team != other;
}

void BotController::pickGoal(nexilis::server::Room& room, uint64_t botId, Bot& bot,
                             const glm::vec3& eye)
{
    // A waypoint that keeps leading into an obstacle is not reachable in a
    // straight line; look around instead.
    if (bot.stuckStreak >= 2 && exploreGoal(bot, eye))
        return;

    // Spawn points cover the open areas of every map. Walk to one in view,
    // usually the one closest to an enemy so bots find each other.
    std::optional<glm::vec3> hunted;
    if (random(0.0f, 1.0f) < 0.7f)
    {
        std::vector<glm::vec3> enemies;
        for (auto id : room.getClients())
            if (id != botId && room.getPlayerHealth(id) > 0.0f && isEnemy(room, botId, id))
                if (auto other = ClientStorage::getClientById(id))
                    enemies.push_back(positionOf(*other));
        if (!enemies.empty())
            hunted = enemies[static_cast<std::size_t>(random(0.0f, enemies.size() - 0.01f))];
    }
    const glm::vec3 knee(0.0f, 30.0f, 0.0f);
    std::optional<glm::vec3> best;
    float bestScore = 0.0f;
    for (std::size_t index = 0; index < nx3d::economy::kGunGameSpawnCount; ++index)
    {
        const auto spawn = nx3d::economy::gunGameSpawn(m_shipment, index);
        const glm::vec3 point(spawn.x, spawn.y, spawn.z);
        if (flatDistance(eye, point) <= 250.0f || !m_authority.lineOfSight(eye, point) ||
            !m_authority.lineOfSight(eye - knee, point - knee))
            continue;
        const float score = hunted ? -flatDistance(point, *hunted) : random(0.0f, 1.0f);
        if (!best || score > bestScore)
        {
            best = point;
            bestScore = score;
        }
    }
    if (best)
    {
        bot.goal = *best;
        bot.hasGoal = true;
        return;
    }
    if (exploreGoal(bot, eye))
        return;
    const float angle = random(0.0f, 6.2831853f);
    bot.goal = eye + glm::vec3(std::cos(angle), 0.0f, std::sin(angle)) * 150.0f;
    bot.hasGoal = true;
}

bool BotController::exploreGoal(Bot& bot, const glm::vec3& eye)
{
    // Walk along a direction with nothing in the way at knee height.
    const glm::vec3 knee(0.0f, 30.0f, 0.0f);
    for (int attempt = 0; attempt < 12; ++attempt)
    {
        const float angle = random(0.0f, 6.2831853f);
        const glm::vec3 direction(std::cos(angle), 0.0f, std::sin(angle));
        const float length = random(250.0f, 700.0f);
        const glm::vec3 point = eye + direction * length;
        if (m_authority.lineOfSight(eye - knee, point - knee))
        {
            bot.goal = point;
            bot.hasGoal = true;
            return true;
        }
    }
    return false;
}

uint8_t BotController::chooseWeapon(nexilis::server::Room& room, uint64_t botId, Bot& bot)
{
    for (uint8_t slot = 1; slot <= 3; ++slot)
    {
        const auto weapon = m_mode.weaponForSlot(botId, slot);
        const auto* object = weapon.empty() ? nullptr : nx3d::findNXObject(weapon);
        if (!object || (object->kind != nx3d::NXObjectKind::firearm &&
                        object->kind != nx3d::NXObjectKind::melee))
            continue;
        if (weapon != bot.weapon &&
            room.onPlayerAction(botId, nx3d::economy::kEquipPrimaryAction + slot - 1))
            bot.weapon = weapon;
        return weapon == bot.weapon ? slot : 0;
    }
    return 0;
}

float BotController::random(float min, float max)
{
    return std::uniform_real_distribution<float>(min, max)(m_random);
}

} // namespace nx3d::server::bot
