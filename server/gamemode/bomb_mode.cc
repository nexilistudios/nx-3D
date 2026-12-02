#include <server/gamemode/bomb_mode.hh>
#include <shared/bomb_damage.hh>
#include <shared/bomb_sites.hh>
#include <shared/player_rules.hh>

#include <nexilis/command_type.hh>
#include <nexilis/object/game_item.hh>
#include <nexilis/room_command_type.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/server/command/command.hh>
#include <nexilis/util.hh>

#include <algorithm>
#include <cmath>
#include <vector>

namespace nx3d::server::gamemode
{
namespace
{
constexpr const char* kT = "Terrorist";
constexpr const char* kCT = "Counter Terrorist";
constexpr float kRoundSeconds = 115.0f;
constexpr float kBombSeconds = nx3d::findNXObject("bomb")->effect.durationSeconds;
constexpr float kPlantSeconds = 3.0f;
constexpr float kDefuseSeconds = 5.0f;
constexpr float kBetweenSeconds = 4.0f;
constexpr float kDefuseRange = 120.0f;
float standingEyeY(float eyeY, float playerHeight)
{
    return eyeY + (playerHeight == nx3d::kCrouchingEyeHeight
                           ? nx3d::kStandingEyeHeight - nx3d::kCrouchingEyeHeight
                           : 0.0f);
}
} // namespace

void BombMode::publish(nexilis::server::Room& room)
{
    using nexilis::server::ClientStorage;
    using nexilis::server::Command;
    for (auto id : room.getClients())
    {
        auto user = ClientStorage::getClientById(id);
        if (!user || !user->isBoostTCPSet())
            continue;
        auto queueIt = std::find(m_queue.begin(), m_queue.end(), id);
        const auto position = queueIt == m_queue.end() ? 0u
                                                       : static_cast<unsigned>(std::distance(m_queue.begin(), queueIt) + 1);
        const char* phase = m_phase == Phase::live ? "live" : m_phase == Phase::post ? "post"
                                                      : m_phase == Phase::finished   ? "finished"
                                                                                     : "waiting";
        Command::ClientMsgType data{
                {"action", "state"}, {"room_id", room.getId()}, {"round", m_round}, {"terrorist_score", m_tScore}, {"counter_terrorist_score", m_ctScore}, {"queue_position", position}, {"phase", phase}, {"team", boost::json::value(room.getPlayerTeam(id))}, {"notice", boost::json::value(m_notice)}, {"seconds", static_cast<double>(std::max(0.0f, m_seconds))}, {"bomb_planted", m_planted}, {"bomb_x", static_cast<double>(m_bombX)}, {"bomb_y", static_cast<double>(m_bombY)}, {"bomb_z", static_cast<double>(m_bombZ)}, {"active", m_players.contains(id)}, {"alive", m_alive.contains(id)}};
        user->boostTCPSend(Command::clientMessageData(nexilis::CommandType::room, "match", 0, data));
    }
}

void BombMode::clearAction()
{
    m_actionPlayer = 0;
    m_action = 0;
    m_actionSeconds = 0.0f;
}

void BombMode::dropBomb(nexilis::server::Room& room, uint64_t playerId)
{
    auto user = nexilis::server::ClientStorage::getClientById(playerId);
    if (!user)
        return;
    const auto playerPos = user->getObject3D().getPosition();
    const float yaw = user->getObject3D().getYaw();
    const nexilis::Vector3f pos{playerPos.x - std::sin(yaw) * 25.0f,
                                playerPos.y - 10.0f,
                                playerPos.z - std::cos(yaw) * 25.0f};
    const nexilis::Vector3f dimensions{1.0f, 1.0f, 1.0f};
    m_groundBombId = nexilis::Util::getRandomUint64();
    room.addGameItem(nexilis::GameItem(m_groundBombId, "bomb", pos, dimensions, "on_ground"));
    const nexilis::nx_data data{
            static_cast<uint8_t>(nexilis::CommandType::room),
            static_cast<uint8_t>(nexilis::RoomCommandType::Root::game_item),
            static_cast<uint8_t>(nexilis::RoomCommandType::GameItemAction::create)};
    room.broadcastToAll(nexilis::server::Command::createRoomCommand(
            room.getId(), *user, data,
            {{"id", m_groundBombId}, {"x", pos.x}, {"y", pos.y}, {"z", pos.z}, {"w", dimensions.x}, {"h", dimensions.y}, {"d", dimensions.z}, {"item_type", boost::json::value("bomb")}, {"status", boost::json::value("on_ground")}, {"filepath", boost::json::value("")}}, 0));
}

void BombMode::onTeamSelected(nexilis::server::Room& room, uint64_t playerId)
{
    m_economy.joined(room, playerId);
    // Halftime calls Room::setPlayerTeam while update() already holds m_mutex.
    if (m_swapping.load())
        return;
    std::lock_guard lock(m_mutex);
    if (m_swapping)
        return;
    m_changedTeams.insert(playerId);
    if (!m_players.contains(playerId) &&
        std::find(m_queue.begin(), m_queue.end(), playerId) == m_queue.end())
    {
        m_queue.push_back(playerId);
        // A queued player is a spectator until admitted at a round boundary.
        room.damagePlayer(playerId, 100.0f);
    }
    if (m_phase == Phase::waiting)
    {
        bool hasT = false;
        bool hasCT = false;
        for (auto id : room.getClients())
        {
            hasT |= room.getPlayerTeam(id) == kT;
            hasCT |= room.getPlayerTeam(id) == kCT;
        }
        if (!hasT || !hasCT)
            m_notice = std::string("Cannot start game because ") +
                       (!hasT ? kT : kCT) + " team is empty";
        else
            m_notice = "Starting round";
    }
    publish(room);
}

bool BombMode::canDamage(uint64_t shooterId, uint64_t targetId) const
{
    std::lock_guard lock(m_mutex);
    return (m_phase == Phase::live || m_phase == Phase::post) &&
           m_alive.contains(shooterId) && m_alive.contains(targetId);
}

bool BombMode::canSelectTeam(uint64_t playerId) const
{
    (void)playerId;
    return true;
}

bool BombMode::preserveEquipmentOnSpawn(uint64_t playerId) const
{
    std::lock_guard lock(m_spawnPolicyMutex);
    return m_preserveSpawns.contains(playerId);
}

bool BombMode::teamAlive(nexilis::server::Room& room, const std::string& team) const
{
    for (auto id : m_alive)
        if (room.getPlayerTeam(id) == team)
            return true;
    return false;
}

bool BombMode::closeToBomb(uint64_t playerId) const
{
    auto user = nexilis::server::ClientStorage::getClientById(playerId);
    if (!user)
        return false;
    auto pos = user->getObject3D().getPosition();
    const float dx = pos.x - m_bombX;
    const float dy = standingEyeY(pos.y, user->getObject3D().getDimensions().y) - m_bombY;
    const float dz = pos.z - m_bombZ;
    return dx * dx + dy * dy + dz * dz <= kDefuseRange * kDefuseRange;
}

bool BombMode::inBombSite(uint64_t playerId) const
{
    auto user = nexilis::server::ClientStorage::getClientById(playerId);
    if (!user)
        return false;
    const auto pos = user->getObject3D().getPosition();
    return nx3d::bomb_sites::at(pos.x,
                                standingEyeY(pos.y, user->getObject3D().getDimensions().y),
                                pos.z) != nullptr;
}

bool BombMode::onAction(nexilis::server::Room& room, uint64_t playerId, uint8_t action)
{
    std::lock_guard lock(m_mutex);
    if (nx3d::economy::itemForAction(action))
        return m_economy.buy(room, playerId, action,
                             m_phase == Phase::live && m_alive.contains(playerId));
    if (action == nx3d::economy::kThrowGrenadeAction || action == nx3d::economy::kThrowSmokeAction)
        return m_economy.throwGrenade(room, playerId,
                                      (m_phase == Phase::live || m_phase == Phase::post) &&
                                              m_alive.contains(playerId),
                                      action == nx3d::economy::kThrowSmokeAction);
    if (action == nx3d::economy::kDropBombAction)
    {
        if (m_phase != Phase::live || m_planted || !m_alive.contains(playerId) ||
            !m_economy.hasBomb(playerId))
            return false;
        m_economy.setBomb(room, playerId, false);
        if (m_actionPlayer == playerId)
            clearAction();
        dropBomb(room, playerId);
        return true;
    }
    if (action == nx3d::economy::kDropPrimaryAction ||
        action == nx3d::economy::kDropSecondaryAction)
    {
        if (m_phase != Phase::live || !m_alive.contains(playerId))
            return false;
        return m_economy.dropWeapon(room, playerId, action);
    }
    if (action == 0)
    {
        if (m_actionPlayer == playerId)
            clearAction();
        return true;
    }
    if (m_phase != Phase::live || !m_alive.contains(playerId))
        return false;
    const auto team = room.getPlayerTeam(playerId);
    if ((action == 1 && !m_planted && team == kT &&
         m_economy.hasBomb(playerId) && inBombSite(playerId)) ||
        (action == 2 && m_planted && team == kCT && closeToBomb(playerId)))
    {
        if (m_actionPlayer != playerId || m_action != action)
        {
            m_actionPlayer = playerId;
            m_action = action;
            m_actionSeconds = 0.0f;
        }
        return true;
    }
    return false;
}

bool BombMode::pickupWeapon(nexilis::server::Room& room, uint64_t id, uint8_t slot,
                            const std::string& weapon)
{
    std::lock_guard lock(m_mutex);
    if (m_phase != Phase::live || !m_alive.contains(id))
        return false;
    if (weapon == "bomb")
    {
        if (m_planted || slot != nx3d::findNXObject("bomb")->slot ||
            !m_economy.pickupBomb(room, id))
            return false;
        m_groundBombId = 0;
        return true;
    }
    return m_economy.pickupWeapon(room, id, slot, weapon);
}

void BombMode::onPlayerDeath(nexilis::server::Room& room, uint64_t killerId, uint64_t victimId)
{
    std::lock_guard lock(m_mutex);
    if ((m_phase != Phase::live && m_phase != Phase::post) || !m_alive.contains(victimId))
        return;
    recordDeath(room, killerId, victimId);
    if (m_phase == Phase::live)
    {
        if (!teamAlive(room, kCT))
            endRound(room, true, "Counter Terrorists eliminated");
        else if (!teamAlive(room, kT) && !m_planted)
            endRound(room, false, "Terrorists eliminated");
    }
    publish(room);
}

void BombMode::recordDeath(nexilis::server::Room& room, uint64_t killerId, uint64_t victimId)
{
    const bool selfKilled = killerId == victimId;
    const auto creditedKiller = selfKilled ? 0 : killerId;
    const bool carriedBomb = m_economy.hasBomb(victimId);
    m_alive.erase(victimId);
    if (m_actionPlayer == victimId)
        clearAction();
    m_economy.died(room, creditedKiller, victimId);
    if (selfKilled)
        m_economy.refillAmmo(room, victimId);
    if (carriedBomb && !m_planted)
        dropBomb(room, victimId);
    room.recordKill(creditedKiller, victimId);
    auto sender = nexilis::server::ClientStorage::getClientById(
            creditedKiller == 0 ? victimId : creditedKiller);
    if (sender)
        room.broadcastToAll(nexilis::server::Command::createRoomLeaderboardCommand(
                room.getId(), *sender,
                nexilis::server::Command::playerStatsEntries(
                        room, creditedKiller == 0 ? std::vector<uint64_t>{victimId}
                                                   : std::vector<uint64_t>{creditedKiller, victimId}),
                0));
}

void BombMode::applyBombExplosionDamage(nexilis::server::Room& room)
{
    // This runs after endRound, so the result is fixed before blast deaths arrive.
    for (auto id : std::vector<uint64_t>(m_alive.begin(), m_alive.end()))
    {
        auto victim = nexilis::server::ClientStorage::getClientById(id);
        if (!victim || room.getPlayerHealth(id) <= 0.0f)
            continue;
        const auto pos = victim->getObject3D().getPosition();
        const float dx = pos.x - m_bombX;
        const float dy = standingEyeY(pos.y, victim->getObject3D().getDimensions().y) - m_bombY;
        const float dz = pos.z - m_bombZ;
        const float damage = nx3d::bombBlastDamage(std::sqrt(dx * dx + dy * dy + dz * dz));
        if (damage <= 0.0f)
            continue;
        const bool killed = room.damagePlayer(id, damage);
        nexilis::nx_data data{
                static_cast<uint8_t>(nexilis::CommandType::room),
                static_cast<uint8_t>(nexilis::RoomCommandType::Root::player_3D),
                static_cast<uint8_t>(nexilis::RoomCommandType::PlayerType::shoot)};
        nexilis::server::Command::ClientMsgType params{
                {"target_id", boost::json::value(id)},
                {"damage", boost::json::value(static_cast<double>(damage))},
                {"new_health", boost::json::value(static_cast<double>(room.getPlayerHealth(id)))}};
        room.broadcastToAll(nexilis::server::Command::createRoomCommand(
                room.getId(), *victim, data, params, 0));
        if (killed)
            recordDeath(room, 0, id);
    }
    publish(room);
}

void BombMode::endRound(nexilis::server::Room& room, bool terroristsWin, const std::string& reason)
{
    if (m_phase != Phase::live)
        return;
    if (terroristsWin)
        ++m_tScore;
    else
        ++m_ctScore;
    m_phase = Phase::post;
    m_seconds = kBetweenSeconds;
    m_notice = std::string(terroristsWin ? "T win: " : "CT win: ") + reason;
    for (auto id : m_players)
    {
        const auto team = room.getPlayerTeam(id);
        if (team != kT && team != kCT)
            continue;
        const bool won = (team == kT) == terroristsWin;
        m_economy.reward(room, id, won ? nx3d::economy::kRoundWinReward : nx3d::economy::kRoundLossReward,
                         won ? "round win" : "round loss");
    }
    clearAction();
    publish(room);
}

void BombMode::startRound(nexilis::server::Room& room)
{
    if (m_round == 12 && m_phase == Phase::post)
    {
        m_swapping = true;
        for (auto id : m_players)
        {
            const auto team = room.getPlayerTeam(id);
            room.setPlayerTeam(id, team == kT ? kCT : kT);
        }
        m_swapping = false;
        m_economy.resetMatch(room, m_players);
        std::swap(m_tScore, m_ctScore);
        auto user = m_players.empty() ? nullptr
                                      : nexilis::server::ClientStorage::getClientById(*m_players.begin());
        if (user)
            room.broadcastToAll(nexilis::server::Command::createRoomLeaderboardCommand(
                    room.getId(), *user,
                    nexilis::server::Command::playerStatsEntries(room, room.getClients()), 0));
    }

    // Admit every queued player at the round boundary. Players arriving during
    // a live round still wait until the current round is over.
    for (auto it = m_queue.begin(); it != m_queue.end();)
    {
        const auto team = room.getPlayerTeam(*it);
        if (team == kT || team == kCT)
        {
            m_players.insert(*it);
            it = m_queue.erase(it);
        }
        else
            ++it;
    }

    bool hasT = false, hasCT = false;
    for (auto id : m_players)
    {
        hasT |= room.getPlayerTeam(id) == kT;
        hasCT |= room.getPlayerTeam(id) == kCT;
    }
    if (!hasT || !hasCT)
    {
        m_phase = Phase::waiting;
        m_notice = std::string("Cannot start game because ") +
                   (!hasT ? kT : kCT) + " team is empty";
        m_seconds = 0.0f;
        publish(room);
        return;
    }

    {
        std::lock_guard spawnLock(m_spawnPolicyMutex);
        m_preserveSpawns.clear();
        if (m_phase == Phase::post && m_round != 12)
            m_preserveSpawns = m_alive;
        for (auto id : m_changedTeams)
            m_preserveSpawns.erase(id);
        m_changedTeams.clear();
    }
    ++m_round;
    m_phase = Phase::live;
    m_seconds = kRoundSeconds;
    m_planted = false;
    if (m_groundBombId)
    {
        const nexilis::nx_data data{
                static_cast<uint8_t>(nexilis::CommandType::room),
                static_cast<uint8_t>(nexilis::RoomCommandType::Root::game_item),
                static_cast<uint8_t>(nexilis::RoomCommandType::GameItemAction::destroy)};
        auto sender = nexilis::server::ClientStorage::getClientById(*m_players.begin());
        if (sender)
            room.broadcastToAll(nexilis::server::Command::createRoomCommand(
                    room.getId(), *sender, data, {{"id", m_groundBombId}}, 0));
        room.deleteGameItem(m_groundBombId);
        m_groundBombId = 0;
    }
    m_notice = "Round live";
    clearAction();
    m_alive = m_players;
    uint64_t bombCarrier = 0;
    for (auto id : m_alive)
        if (room.getPlayerTeam(id) == kT && (bombCarrier == 0 || id < bombCarrier))
            bombCarrier = id;
    for (auto id : m_players)
    {
        room.resetPlayerHealth(id);
        const bool preserveEquipment = preserveEquipmentOnSpawn(id);
        room.spawnPlayer(id);
        if (preserveEquipment)
            m_economy.refillAmmo(room, id);
        m_economy.respawned(room, id, id == bombCarrier, preserveEquipment);
        if (id == bombCarrier)
            room.onPlayerAction(id, nx3d::economy::kEquipBombAction);
        auto user = nexilis::server::ClientStorage::getClientById(id);
        if (!user)
            continue;
        nexilis::nx_data bytes{
                static_cast<uint8_t>(nexilis::CommandType::room),
                static_cast<uint8_t>(nexilis::RoomCommandType::Root::player_3D),
                static_cast<uint8_t>(nexilis::RoomCommandType::PlayerType::respawn)};
        room.broadcastToAll(nexilis::server::Command::createRoomCommand(
                room.getId(), *user, bytes, {{"target_id", id}}, 0));
    }
    {
        std::lock_guard spawnLock(m_spawnPolicyMutex);
        m_preserveSpawns.clear();
    }
    publish(room);
}

void BombMode::reconcile(nexilis::server::Room& room)
{
    const auto& clients = room.getClients();
    m_economy.reconcile(clients);
    auto present = [&clients](uint64_t id)
    {
        return std::find(clients.begin(), clients.end(), id) != clients.end();
    };
    std::erase_if(m_queue, [&](uint64_t id)
                  { return !present(id); });
    std::erase_if(m_players, [&](uint64_t id)
                  { return !present(id); });
    std::erase_if(m_alive, [&](uint64_t id)
                  { return !present(id); });
    std::erase_if(m_changedTeams, [&](uint64_t id)
                  { return !present(id); });
    if (!present(m_actionPlayer))
        clearAction();
}

void BombMode::update(nexilis::server::Room& room, float dt)
{
    m_economy.updateGrenades(room, dt);
    std::lock_guard lock(m_mutex);
    reconcile(room);
    if (m_phase == Phase::live && !m_planted)
    {
        uint64_t nextCarrier = 0;
        bool alreadyCarried = false;
        for (auto id : m_alive)
        {
            if (room.getPlayerTeam(id) != kT)
                continue;
            alreadyCarried |= m_economy.hasBomb(id);
            if (nextCarrier == 0 || id < nextCarrier)
                nextCarrier = id;
        }
        if (!alreadyCarried && !m_groundBombId && nextCarrier)
            m_economy.setBomb(room, nextCarrier, true);
    }
    m_publishClock += dt;
    if (m_phase == Phase::waiting && m_publishClock >= 1.0f)
        startRound(room);
    else if (m_phase == Phase::live)
    {
        m_seconds -= dt;
        if (m_actionPlayer && m_alive.contains(m_actionPlayer))
        {
            if ((m_action == 1 &&
                 (!m_economy.hasBomb(m_actionPlayer) || !inBombSite(m_actionPlayer))) ||
                (m_action == 2 && !closeToBomb(m_actionPlayer)))
                clearAction();
            else
            {
                m_actionSeconds += dt;
                if (m_action == 1 && m_actionSeconds >= kPlantSeconds)
                {
                    auto user = nexilis::server::ClientStorage::getClientById(m_actionPlayer);
                    if (user)
                    {
                        auto pos = user->getObject3D().getPosition();
                        m_bombX = pos.x;
                        m_bombY = standingEyeY(pos.y, user->getObject3D().getDimensions().y);
                        m_bombZ = pos.z;
                        m_planted = true;
                        m_economy.setBomb(room, m_actionPlayer, false);
                        m_seconds = kBombSeconds;
                        m_notice = "Bomb planted";
                        m_economy.reward(room, m_actionPlayer, nx3d::economy::kPlantReward,
                                         "bomb planted");
                    }
                    clearAction();
                    publish(room);
                }
                else if (m_action == 2 && m_actionSeconds >=
                                                  (m_economy.hasDefuseKit(m_actionPlayer) ? kDefuseSeconds * 0.5f : kDefuseSeconds))
                {
                    m_economy.reward(room, m_actionPlayer, nx3d::economy::kDefuseReward,
                                     "bomb defused");
                    m_planted = false;
                    endRound(room, false, "Bomb defused");
                }
            }
        }
        if (m_phase == Phase::live)
        {
            if (!teamAlive(room, kCT))
                endRound(room, true, "Counter Terrorists eliminated");
            else if (!teamAlive(room, kT) && !m_planted)
                endRound(room, false, "Terrorists eliminated");
            else if (m_seconds <= 0.0f)
            {
                const bool exploded = m_planted;
                endRound(room, exploded, exploded ? "Bomb exploded" : "Time expired");
                if (exploded)
                    applyBombExplosionDamage(room);
            }
        }
    }
    else if (m_phase == Phase::post)
    {
        m_seconds -= dt;
        if (m_seconds <= 0.0f)
        {
            if (m_tScore >= 13 || m_ctScore >= 13 || m_round >= 24)
            {
                m_phase = Phase::finished;
                m_seconds = 15.0f;
                m_notice = m_tScore == m_ctScore ? "Match drawn" : "Match finished";
            }
            else
                startRound(room);
            publish(room);
        }
    }
    else if (m_phase == Phase::finished)
    {
        m_seconds -= dt;
        if (m_seconds <= 0.0f)
        {
            newMatchStarted(room);
            m_round = m_tScore = m_ctScore = 0;
            m_phase = Phase::waiting;
            room.resetPlayerStats();
            const auto players = room.getClients();
            if (!players.empty())
            {
                auto sender = nexilis::server::ClientStorage::getClientById(players.front());
                if (sender)
                    room.broadcastToAll(nexilis::server::Command::createRoomLeaderboardCommand(
                            room.getId(), *sender,
                            nexilis::server::Command::playerStatsEntries(room, players), 0));
            }
            m_economy.resetMatch(room, m_players);
            startRound(room);
        }
    }
    if (m_publishClock >= 1.0f)
    {
        m_publishClock = 0.0f;
        publish(room);
    }
}
} // namespace nx3d::server::gamemode
