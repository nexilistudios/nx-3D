#include <server/gamemode/game_mode_registry.hh>
#include <server/gamemode/gungame_mode.hh>
#include <server/room_policy.hh>
#include <tests/server_event_test.hh>
#include <shared/brush_map.hh>
#include <shared/ammunition.hh>
#include <shared/economy.hh>
#include <shared/bullet_hole.hh>
#include <shared/fall_death.hh>
#include <shared/gungame.hh>
#include <shared/kill_feed.hh>
#include <shared/match_start.hh>
#include <shared/player_rules.hh>

#include <nexilis/client/packet.hh>
#include <nexilis/command_type.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/server/command/command.hh>
#include <nexilis/server/room_storage.hh>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

class TestProtocol : public nexilis::NXProtocol
{
public:
    void start() override
    {
    }
    void stop() override
    {
    }
    NXProtocol::Type getType() override
    {
        return NXProtocol::Type::BOOST_TCP_SERVER;
    }
};
} // namespace

int main()
{
    using namespace nexilis;
    using Registry = nx3d::server::gamemode::GameModeRegistry;
    try
    {
        server::User roomCreator(42, "127.0.0.1");
        server::RoomStorage::setClientCreationHandler(
                [](const server::User&, const RoomData& data)
                { return nx3d::server::allowsClientRoomCreation(data); });
        require(server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Shipment DM | friends", 1001, RoomData::Context::_3D, 8)),
                "Valid client room creation was denied");
        require(server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Dust2 GunGame | friends", 1002, RoomData::Context::_3D, 16)),
                "Valid Dust2 room creation was denied");
        require(nx3d::server::allowsClientRoomCreation(
                        RoomData(42, "Dust2 DM FF | friends", 1006, RoomData::Context::_3D, 8)) &&
                nx3d::server::allowsClientRoomCreation(
                        RoomData(42, "Shipment Bomb FF | friends", 1007, RoomData::Context::_3D, 8)) &&
                !nx3d::server::allowsClientRoomCreation(
                        RoomData(42, "Dust2 GunGame FF | friends", 1008, RoomData::Context::_3D, 8)) &&
                nx3d::teamDamageEnabled("Dust2 DM FF | friends") &&
                nx3d::teamDamageEnabled("Shipment Bomb FF | friends") &&
                !nx3d::teamDamageEnabled("Dust2 DM | friends") &&
                !nx3d::supportsTeamDamageOption(nx3d::GameMode::gungame),
                "Room team damage configuration was not classified correctly");
        require(!server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Shipment DM | friends", 1003, RoomData::Context::_2D, 8)) &&
                !server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Shipment DM | friends", 1004, RoomData::Context::_3D, 17)) &&
                !server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Unknown | friends", 1005, RoomData::Context::_3D, 8)) &&
                !server::RoomStorage::allowsClientCreation(roomCreator,
                        RoomData(42, "Shipment DM |   ", 1006, RoomData::Context::_3D, 8)),
                "Unsupported client room creation was allowed");
        client::ClientConfig config;
        client::ClientAPI shooter(config), victim(config);
        shooter.setClientId(10);
        victim.setClientId(20);
        auto addUser = [](uint64_t id, client::ClientAPI& api)
        {
            require(api.readMessage(server::Command::clientMessageData(
                            CommandType::room, "management", 0,
                            {{"action", "create"}, {"room_id", 777}, {"client_id", id}, {"room_name", "test"}, {"room_context", 1}})) == client::ReadResult::success,
                    "Test client could not join room messages");
            auto user = std::make_unique<server::User>(id, "127.0.0.1");
            user->setRoomId(777);
            user->setUsername("player_" + std::to_string(id));
            user->setBoostTCPSend([&api](const nx_data& data)
                                  { require(api.readMessage(data) == client::ReadResult::success,
                                            "Client rejected deathmatch message"); });
            server::ClientStorage::add(std::move(user));
        };
        addUser(10, shooter);
        addUser(20, victim);
        auto announce = [](client::ClientAPI& api, uint64_t id)
        {
            require(api.readMessage(server::Command::clientMessageData(
                            CommandType::room, "management", 0,
                            {{"action", "join"}, {"room_id", 777}, {"client_id", id}, {"username", boost::json::value("player_" + std::to_string(id))}})) ==
                            client::ReadResult::success,
                    "Test client could not register room player");
        };
        for (auto* api : {&shooter, &victim})
        {
            announce(*api, 10);
            announce(*api, 20);
        }

        // Register callbacks before adding more rooms, as the real server does.
        for (uint64_t id = 777; id < 780; ++id)
        {
            server::RoomStorage::add(server::Room(RoomData(
                    10, id == 778 ? std::string(nx3d::kShipmentRoomName) :
                        id == 777 ? "Dust2 DM FF | test" : "test", id)));
            Registry::assignRoom(*server::RoomStorage::getRoomById(id), nx3d::GameMode::deathmatch);
        }
        auto room = server::RoomStorage::getRoomById(777);
        auto noTeamDamageRoom = server::RoomStorage::getRoomById(778);
        noTeamDamageRoom->setPlayerTeam(10, "Terrorist");
        noTeamDamageRoom->setPlayerTeam(20, "Terrorist");
        require(!noTeamDamageRoom->isTeamDamageEnabled() &&
                        noTeamDamageRoom->canDamage(10, 20) &&
                        noTeamDamageRoom->canDamage(10, 10),
                "Default room combat policy was not configured correctly");
        room->addAdmittedUser(roomCreator.getId());
        require(room->allowsUser(roomCreator), "Admitted game room rejected a new player");
        room->joinRoom(10);
        room->joinRoom(20);
        require(room->canBroadcast(10, "hello", false), "Player chat was rejected");
        require(!room->canBroadcast(10, "", false), "Empty chat was accepted");
        require(room->canEmitAudioEvent(10, 4, Vector3f{}), "Player shot audio was rejected");
        require(room->canEmitAudioEvent(10, 12, Vector3f{}), "AWP shot audio was rejected");
        require(room->canEmitAudioEvent(10, 13, Vector3f{}), "Shotgun audio was rejected");
        require(!room->canEmitAudioEvent(10, 255, Vector3f{}), "Unknown audio was accepted");
        server::ServerConfig settings;
        // This fixture fires hundreds of shots back-to-back to exercise
        // death/respawn; production keeps its separate fire-rate limit.
        settings.getGameplayLimits().setMaxShootingRate(0.0f);
        settings.getGameplayLimits().setMaxDamagePerShot(nx3d::kMaxDamagePerShot);
        server::Command command(settings);
        TestProtocol protocol;
        auto sendAsShooter = [&](const nx_data& packet)
        {
            nx_data payload(packet.begin() + 16, packet.end());
            return command.read(payload, *server::ClientStorage::getClientById(10), protocol, 1);
        };
        const auto beforeTeam = server::ClientStorage::getClientById(10)->getObject3D().getPosition();
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, 0.0f, 0.0f}, 0.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Movement before team selection was reported as invalid");
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, 7.0f, 0.0f}, 0.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Combined movement button flags were rejected");
        require(server::ClientStorage::getClientById(10)->getObject3D().getPosition().x == beforeTeam.x,
                "Movement before team selection changed server position");
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f},
                        0.0f, 0.0f)) == server::CommandResult::invalid_input,
                "Non-finite movement was accepted before team selection");
        room->setPlayerTeam(10, "Terrorist");
        auto shopper = server::ClientStorage::getClientById(10);
        const auto startPosition = shopper->getObject3D().getPosition();
        require(startPosition.x != beforeTeam.x || startPosition.z != beforeTeam.z,
                "Deathmatch did not spawn the first player at the start of the countdown");
        int matchStartMilliseconds = 0;
        require(nx3d::match_start::decode(latestServerEvent(shooter, nx3d::match_start::kEvent),
                                          matchStartMilliseconds) &&
                        matchStartMilliseconds == nx3d::match_start::kMilliseconds,
                "Deathmatch did not announce the full countdown");
        require(room->onMovementInput(10, Vector3f{1.0f, 1.0f, 0.0f}, 1.0f),
                "Valid movement packet was rejected during the countdown");
        Registry::update(1.0f);
        room->setPlayerTeam(20, "Counter Terrorist");
        require(nx3d::match_start::decode(latestServerEvent(victim, nx3d::match_start::kEvent),
                                          matchStartMilliseconds) && matchStartMilliseconds == 4000 &&
                        nx3d::match_start::decode(latestServerEvent(shooter, nx3d::match_start::kEvent),
                                                  matchStartMilliseconds) &&
                        matchStartMilliseconds == nx3d::match_start::kMilliseconds,
                "Team selection restarted the countdown for existing players");
        require(!room->canDamage(10, 20) && !room->onPlayerAction(10, 12) &&
                        shopper->getObject3D().getPosition().x == startPosition.x,
                "Player moved or could act during the countdown");
        victim.consumeAnimationEvents();
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 2)) ==
                        server::CommandResult::success,
                "A shot packet during the countdown caused a command error");
        const auto countdownAnimations = victim.consumeAnimationEvents();
        require(std::none_of(countdownAnimations.begin(), countdownAnimations.end(),
                             [](const auto& event) { return event.state == "shooting"; }),
                "A player fired during the match countdown");
        Registry::update(nx3d::match_start::kSeconds - 1.0f);
        require(room->canDamage(10, 20) &&
                        nx3d::match_start::decode(latestServerEvent(victim, nx3d::match_start::kEvent),
                                                  matchStartMilliseconds) && matchStartMilliseconds == 0,
                "Deathmatch did not unlock at the end of the countdown");
        shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        require(room->onPlayerAction(10, 12), "Terrorist could not buy Desert Eagle at spawn");
        nx3d::economy::Snapshot purchase;
        require(nx3d::economy::decode(latestServerEvent(shooter, "economy"), purchase) &&
                        purchase.money == 100 && purchase.weapon == "deagle",
                "Weapon purchase did not update equipment and money");
        require(sendAsShooter(client::Packet::Room::Player3D::matchAction(
                        shooter, nx3d::economy::kEquipSecondaryAction)) ==
                        server::CommandResult::success,
                "Server rejected the owned equipped weapon");
        {
            const auto events = victim.consumeAnimationEvents();
            require(std::any_of(events.begin(), events.end(),
                                [](const auto& event)
                                { return event.client_id == 10 && event.state == "equipped" &&
                                         event.weapon == "deagle"; }),
                    "Server did not broadcast the equipped weapon");
        }
        room->setPlayerTeam(20, "Terrorist");
        server::ClientStorage::getClientById(20)->getObject3D().setPosition(
                Vector3f{-592.0f, 215.0f, 700.0f});
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 2)) ==
                        server::CommandResult::success &&
                        room->getPlayerHealth(20) < 100.0f,
                "Enabled team damage did not allow a teammate bullet hit");
        shooter.consumeDamageEvents();
        const auto bodyDamage = victim.consumeDamageEvents();
        require(bodyDamage.size() == 1 && bodyDamage.front().damage == 35.0f,
                "Desert Eagle body hit changed damage");
        const auto nonlethalEvents = victim.consumeServerRoomEvents();
        require(std::none_of(nonlethalEvents.begin(), nonlethalEvents.end(),
                             [](const auto& event) { return event.event == nx3d::kill_feed::kEvent; }),
                "A nonlethal hit was announced in the kill feed");
        room->resetPlayerHealth(20);
        server::ClientStorage::getClientById(20)->getObject3D().setPosition(
                Vector3f{-587.0f, 247.0f, 700.0f});
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 2)) ==
                        server::CommandResult::success,
                "Desert Eagle leg shot was rejected");
        const auto legDamage = victim.consumeDamageEvents();
        require(legDamage.size() == 1 && legDamage.front().damage == 17.5f,
                "Desert Eagle leg shot did not deal half body damage");
        nx3d::BulletHole wallMark;
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, -1.0f, 0.0f}, 2)) ==
                        server::CommandResult::success &&
                        nx3d::decodeBulletHole(latestServerEvent(shooter, "bullet_hole"), wallMark) &&
                        latestServerEvent(victim, "bullet_hole") ==
                                nx3d::encodeBulletHole(wallMark) &&
                        wallMark.normal.y > 0.5f,
                "Accepted shot did not broadcast the same map impact to both clients");
        room->setPlayerTeam(20, "Terrorist");
        const auto replay = victim.consumeServerRoomEvents();
        require(std::any_of(replay.begin(), replay.end(), [&](const auto& event)
                            { return event.event == "bullet_hole" &&
                                     event.payload.is_string() &&
                                     event.payload.as_string() == nx3d::encodeBulletHole(wallMark); }),
                "Existing bullet hole was not replayed on team admission");
        shooter.consumeDamageEvents();
        room->setPlayerTeam(20, "Counter Terrorist");
        room->resetPlayerHealth(20);
        shopper->getObject3D().setPosition(Vector3f{0.0f, 0.0f, 0.0f});
        require(!room->onPlayerAction(10, 13), "Remote purchase was accepted");
        const auto originalPosition = shopper->getObject3D().getPosition();
        require(sendAsShooter(client::Packet::Room::Player3D::position(
                        shooter, Vector3f{4000.0f, 400.0f, 4000.0f})) ==
                        server::CommandResult::invalid_input,
                "Client position packet bypassed server movement");
        require(shopper->getObject3D().getPosition().x == originalPosition.x,
                "Rejected position changed server state");
        require(sendAsShooter(client::Packet::Room::Player3D::shoot(shooter, 20, 35.0f)) ==
                        server::CommandResult::invalid_input,
                "Client target/damage packet bypassed server hit test");
        require(room->getPlayerHealth(20) == 100.0f, "Spoofed damage was accepted");
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success,
                "Unowned weapon request was not handled");
        require(room->getPlayerHealth(20) == 100.0f, "Unowned weapon dealt damage");
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 1.0f, 0.0f}, 2)) ==
                        server::CommandResult::success,
                "Owned weapon shot was rejected");
        require(sendAsShooter(client::Packet::Room::Player3D::reload(shooter, 2)) ==
                        server::CommandResult::success,
                "Reload request was rejected");
        {
            const auto events = victim.consumeAnimationEvents();
            require(std::any_of(events.begin(), events.end(),
                                [](const auto& event)
                                { return event.client_id == 10 && event.state == "reloading" &&
                                         event.weapon == "deagle" && event.duration > 2.0f; }),
                    "Server did not broadcast the accepted reload animation");
            const auto ownEvents = shooter.consumeAnimationEvents();
            require(std::any_of(ownEvents.begin(), ownEvents.end(),
                                [](const auto& event)
                                { return event.client_id == 10 && event.state == "reloading" &&
                                         event.weapon == "deagle"; }),
                    "Server did not confirm reload to the shooter");
        }

        // Direction and button flags are bounded; client delta time is ignored.
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{100000.0f, 100000.0f, 0.0f}, 1000.0f, 0.0f)) ==
                        server::CommandResult::invalid_input,
                "Unbounded movement intent was accepted");
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, 0.0f, 0.0f}, 1000.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Bounded movement intent was rejected");
        const auto afterMove = shopper->getObject3D().getPosition();
        require(std::abs(afterMove.x - originalPosition.x) <= nx3d::kWalkSpeed * 0.1f + 1.0f,
                "Forged movement speed or delta moved the server player too far");

        // A stalled server tick must advance the missing time in smaller
        // physics steps instead of clamping it away and slowing the player.
        const Vector3f stallStart{-592.0f, 192.0f, 764.0f};
        shopper->getObject3D().setPosition(stallStart);
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, 0.0f, 0.0f}, 0.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Movement before the stalled tick was rejected");
        Registry::update(0.1f);
        const auto afterStall = shopper->getObject3D().getPosition();
        require(afterStall.x - stallStart.x >= nx3d::kWalkSpeed * 0.1f - 5.0f,
                "A slow server tick discarded movement time");
        const auto selfView = shooter.getClientPosition3D(10);
        const auto remoteView = victim.getClientPosition3D(10);
        require(std::abs(selfView.x - afterStall.x) < 0.01f &&
                std::abs(selfView.y - afterStall.y) < 0.01f &&
                std::abs(selfView.z - afterStall.z) < 0.01f &&
                std::abs(remoteView.x - afterStall.x) < 0.01f &&
                std::abs(remoteView.y - afterStall.y) < 0.01f &&
                std::abs(remoteView.z - afterStall.z) < 0.01f,
                "Local and remote clients disagree on the server player position");

        const auto groundItem = client::Packet::Room::GameItem::create(
                shooter, originalPosition, Vector3f{1, 1, 1},
                "ak47:30:90", "on_ground", "");
        require(sendAsShooter(groundItem) == server::CommandResult::failure,
                "Client created a weapon pickup");
        require(sendAsShooter(client::Packet::Room::Player3D::matchAction(
                        shooter, nx3d::economy::kDropSecondaryAction)) ==
                        server::CommandResult::success,
                "Server rejected a legitimate weapon drop");
        require(room->getGameItems().size() == 1, "Server did not create the pickup");
        const auto itemId = room->getGameItems().front().getId();
        require(sendAsShooter(client::Packet::Room::GameItem::destroy(shooter, itemId)) ==
                        server::CommandResult::failure,
                "Client removed a server weapon pickup");
        require(sendAsShooter(client::Packet::Room::GameItem::update(
                        shooter, itemId, "on_ground")) == server::CommandResult::failure,
                "Client changed a weapon status without picking it up");
        const auto pickupPosition = shopper->getObject3D().getPosition();
        shopper->getObject3D().setPosition(Vector3f{4000, 100, 4000});
        require(sendAsShooter(client::Packet::Room::GameItem::update(
                        shooter, itemId, "picked_up")) == server::CommandResult::failure,
                "Client picked up a distant weapon");
        shopper->getObject3D().setPosition(pickupPosition);
        require(sendAsShooter(client::Packet::Room::GameItem::update(
                        shooter, itemId, "picked_up")) == server::CommandResult::success,
                "Server rejected a nearby weapon pickup");
        require(room->getGameItems().empty(),
                "Server did not consume the pickup");
        require(sendAsShooter(client::Packet::Room::GameItem::update(
                        shooter, itemId, "picked_up")) == server::CommandResult::invalid_input,
                "Server allowed the same weapon to be picked up twice");

        room->spawnPlayer(10);
        shopper->getObject3D().setPosition(Vector3f(pickupPosition.x,
                                                    pickupPosition.y + 100.0f,
                                                    pickupPosition.z));
        const float airborneY = shopper->getObject3D().getPosition().y;
        Registry::update(0.05f);
        require(shopper->getObject3D().getPosition().y < airborneY,
                "Server stopped gravity when movement packets stopped");

        room->spawnPlayer(10);
        // The generated spawn can be next to map geometry that blocks standing.
        // Exercise stance changes at the known open position used by this fixture.
        shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        const auto standingPosition = shopper->getObject3D().getPosition();
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, static_cast<float>(nx3d::kMoveSilentWalk), 0.0f},
                        0.0f, 0.0f)) == server::CommandResult::success,
                "Silent walk input was rejected");
        Registry::update(0.05f);
        require(shopper->getObject3D().getPosition().x - standingPosition.x <=
                        nx3d::kSilentWalkSpeed * 0.05f + 0.1f,
                "Silent walk exceeded its server speed limit");
        auto animationEvents = victim.consumeAnimationEvents();
        require(std::any_of(animationEvents.begin(), animationEvents.end(),
                            [](const auto& event)
                            { return event.client_id == 10 && event.state == "sneaking"; }),
                "Server did not broadcast the sneaking animation");
        const auto beforeCrouch = shopper->getObject3D().getPosition();
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{0.0f, static_cast<float>(nx3d::kMoveCrouch), 0.0f},
                        0.0f, 0.0f)) == server::CommandResult::success,
                "Crouch input was rejected");
        Registry::update(0.05f);
        animationEvents = victim.consumeAnimationEvents();
        require(std::any_of(animationEvents.begin(), animationEvents.end(),
                            [](const auto& event)
                            { return event.client_id == 10 && event.state == "crouching"; }),
                "Server did not broadcast the crouching animation");
        require(shopper->getObject3D().getDimensions().y == nx3d::kCrouchingEyeHeight &&
                        shopper->getObject3D().getPosition().y < beforeCrouch.y - 20.0f,
                "Server did not lower the crouched player");
        const auto crouchedSnapshots = victim.getRemotePlayersSnapshot(777, 20);
        const auto crouchedRemote = std::find_if(crouchedSnapshots.begin(), crouchedSnapshots.end(),
                                               [](const auto& player) { return player.id == 10; });
        require(crouchedRemote != crouchedSnapshots.end() &&
                        crouchedRemote->h == nx3d::kCrouchingEyeHeight,
                "Crouch stance was not replicated to other clients");
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{0.0f, 0.0f, 0.0f}, 0.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Stand input was rejected");
        Registry::update(0.05f);
        require(shopper->getObject3D().getDimensions().y == nx3d::kStandingEyeHeight,
                "Server did not restore standing height");
        require(sendAsShooter(client::Packet::Room::Player3D::movement(
                        shooter, Vector3f{1.0f, 0.0f, 0.0f}, 0.0f, 0.0f)) ==
                        server::CommandResult::success,
                "Running input was rejected");
        Registry::update(0.05f);
        animationEvents = victim.consumeAnimationEvents();
        require(std::any_of(animationEvents.begin(), animationEvents.end(),
                            [](const auto& event)
                            { return event.client_id == 10 && event.state == "running"; }),
                "Server did not broadcast the running animation");

        for (uint64_t kill = 1; kill <= 100; ++kill)
        {
            auto target = server::ClientStorage::getClientById(20);
            shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
            target->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
            require(sendAsShooter(client::Packet::Room::Player3D::fire(
                            shooter, Vector3f{0.0f, 0.0f, -1.0f}, 3)) ==
                            server::CommandResult::success,
                    "Knife hit rejected");
            if (kill == 1)
            {
                animationEvents = victim.consumeAnimationEvents();
                require(std::any_of(animationEvents.begin(), animationEvents.end(),
                                    [](const auto& event)
                                    { return event.client_id == 10 && event.state == "shooting" &&
                                             event.weapon == "knife"; }),
                        "Server did not broadcast the shooting animation");
            }
            require(room->getPlayerHealth(20) == 0.0f, "Knife did not kill in one hit");
            require(victim.consumeRespawnEvents().empty(), "Victim respawned too early");
            Registry::update(1.9f);
            require(room->getPlayerHealth(20) == 0.0f, "Respawn delay was too short");
            Registry::update(0.2f);
            require(room->getPlayerHealth(20) == 100.0f, "Victim was not revived");
            require(room->getPlayerKills(10) == kill, "Kill count incorrect");
            require(room->getPlayerDeaths(20) == kill, "Death count incorrect");
            for (auto* api : {&shooter, &victim})
            {
                auto damage = api->consumeDamageEvents();
                require(damage.size() == 1 && damage.front().new_health == 0.0f,
                        "Knife damage event incorrect");
                auto respawns = api->consumeRespawnEvents();
                require(respawns.size() == 1 && respawns.front().target_id == 20, "Respawn event incorrect");
                auto boards = api->consumeLeaderboardEvents();
                require(boards.size() == 1 && boards.front().entries.size() == 2, "Leaderboard delta incorrect");
                require(boards.front().entries[0].kills == kill, "Client kill count incorrect");
                require(boards.front().entries[1].deaths == kill, "Client death count incorrect");
                require(api->consumeRespawnEvents().empty(), "Respawn consumed twice");
            }
        }

        auto fallingPlayer = server::ClientStorage::getClientById(20);
        fallingPlayer->getObject3D().setPosition(Vector3f{0.0f, nx3d::kFallDeathY + 1.0f, 0.0f});
        Registry::update(1.0f / 60.0f);
        require(room->getPlayerDeaths(20) == 100, "Player died above the fall plane");
        fallingPlayer->getObject3D().setPosition(Vector3f{0.0f, nx3d::kFallDeathY - 1.0f, 0.0f});
        Registry::update(1.0f / 60.0f);
        require(room->getPlayerDeaths(20) == 101, "Falling did not count as a death");
        require(room->getPlayerKills(10) == 100, "Falling credited another player with a kill");
        nx3d::kill_feed::Entry kill;
        require(nx3d::kill_feed::decode(latestServerEvent(victim, "kill_feed"), kill) &&
                        kill.killerId == 0 && kill.victimId == 20 && kill.victim == "player_20" &&
                        kill.weapon == "fall" && !kill.headshot,
                "Fall death was announced with the wrong kill feed details");
        require(victim.consumeDamageEvents().size() == 1, "Falling did not send damage");
        require(victim.consumeRespawnEvents().empty(), "Falling respawned too early");
        Registry::update(2.1f);
        require(victim.consumeRespawnEvents().size() == 1, "Falling did not respawn the victim");

        Registry::update(1.0f / 60.0f);
        require(room->getPlayerDeaths(20) == 101, "One fall caused multiple deaths");
        fallingPlayer->getObject3D().setPosition(Vector3f{0.0f, 0.0f, 0.0f});
        Registry::update(1.0f / 60.0f);
        fallingPlayer->getObject3D().setPosition(Vector3f{0.0f, -600.0f, 0.0f});
        Registry::update(1.0f / 60.0f);
        require(room->getPlayerDeaths(20) == 102, "A later fall did not count as a death");
        nx3d::economy::Snapshot balance;
        require(nx3d::economy::decode(latestServerEvent(shooter, "economy"), balance) &&
                        balance.money == nx3d::economy::kMaximumMoney,
                "Kill rewards did not respect the money cap");

        room->resetPlayerHealth(20);
        shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        require(room->onPlayerAction(10, 24) &&
                        room->onPlayerAction(10, nx3d::economy::kEquipPrimaryAction),
                "Shotgun could not be bought and equipped");
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 215.0f, 700.0f});
        victim.consumeDamageEvents();
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success,
                "Shotgun blast was rejected");
        const auto shotgunHits = victim.consumeDamageEvents();
        require(shotgunHits.size() == 1 && shotgunHits.front().damage > 40.0f &&
                        shotgunHits.front().new_health == room->getPlayerHealth(20),
                "Shotgun pellets did not combine into one authoritative damage event");
        require(room->onPlayerAction(10, nx3d::economy::kDropPrimaryAction),
                "Shotgun could not be dropped");
        const auto droppedShotgun = std::find_if(room->getGameItems().begin(),
                                                 room->getGameItems().end(),
                                                 [](const auto& item)
                                                 { return item.getType().starts_with("shotgun:"); });
        require(droppedShotgun != room->getGameItems().end() &&
                        droppedShotgun->getType() == nx3d::ammunition::encodePickup("shotgun", 7, 24),
                "Shotgun did not consume one shell from its eight-round tube");
        room->resetPlayerHealth(20);
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        require(room->onPlayerAction(10, 23) &&
                        room->onPlayerAction(10, nx3d::economy::kEquipPrimaryAction),
                "AWP could not be bought and equipped");
        for (const auto& shot : std::array<std::array<float, 3>, 3>{{
                     {-592.0f, 215.0f, 100.0f},
                     {-592.0f, 192.0f, 300.0f},
                     {-587.0f, 247.0f, 70.0f}}})
        {
            room->resetPlayerHealth(20);
            fallingPlayer->getObject3D().setPosition(Vector3f{shot[0], shot[1], 700.0f});
            victim.consumeDamageEvents();
            require(sendAsShooter(client::Packet::Room::Player3D::fire(
                            shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                            server::CommandResult::success,
                    "AWP shot was rejected");
            const auto hits = victim.consumeDamageEvents();
            if (hits.size() != 1 || hits.front().damage != shot[2])
                throw std::runtime_error("AWP hit at height " + std::to_string(shot[1]) +
                                         " dealt " + (hits.empty() ? "no damage" :
                                         std::to_string(hits.front().damage)) +
                                         " instead of " + std::to_string(shot[2]));
            if (room->getPlayerHealth(20) == 0.0f)
                require(nx3d::kill_feed::decode(latestServerEvent(victim, "kill_feed"), kill) &&
                                kill.killerId == 10 && kill.victimId == 20 && kill.weapon == "awp" &&
                                kill.headshot == (shot[2] == 300.0f),
                        "Kill feed did not distinguish AWP body kills and headshots");
        }
        require(room->onPlayerAction(10, nx3d::economy::kDropPrimaryAction),
                "AWP could not be dropped");
        const auto droppedAwp = std::find_if(room->getGameItems().begin(),
                                             room->getGameItems().end(),
                                             [](const auto& item)
                                             { return item.getType().starts_with("awp:"); });
        require(droppedAwp != room->getGameItems().end() &&
                        droppedAwp->getType() == nx3d::ammunition::encodePickup("awp", 7, 30),
                "AWP did not start with a 10-round magazine and three reserves");
        room->resetPlayerHealth(20);
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        require(room->onPlayerAction(10, 21) &&
                        room->onPlayerAction(10, nx3d::economy::kEquipPrimaryAction),
                "Launcher could not be bought and equipped");
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success,
                "Launcher shot was rejected");
        nx3d::economy::LauncherProjectile projectile;
        require(nx3d::economy::decodeLauncher(latestServerEvent(victim, "launcher"), projectile) &&
                        projectile.owner == 10 && projectile.flightSeconds > 0.0f,
                "Launcher projectile was not broadcast");
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success,
                "Deathmatch launcher shot command failed");
        const auto emptyLauncherEvents = victim.consumeServerRoomEvents();
        require(std::none_of(emptyLauncherEvents.begin(), emptyLauncherEvents.end(),
                             [](const auto& event) { return event.event == "launcher"; }),
                "Deathmatch launcher fired again without reloading");
        require(room->getPlayerHealth(20) == 100.0f,
                "Launcher exploded before its projectile arrived");
        Registry::update(projectile.flightSeconds + 0.01f);
        require(room->getPlayerHealth(20) > 0.0f && room->getPlayerHealth(20) < 100.0f,
                "Deathmatch launcher blast did not deal nonlethal damage to a full-health opponent");
        require(room->getPlayerHealth(10) < 100.0f,
                "Own launcher projectile did not cause self damage");

        room->resetPlayerHealth(10);
        shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        require(room->onPlayerAction(10, 19) &&
                        room->onPlayerAction(10, nx3d::economy::kThrowGrenadeAction),
                "HE grenade could not be bought and thrown");
        nx3d::economy::GrenadeThrow ownGrenade;
        require(nx3d::economy::decodeGrenade(latestServerEvent(shooter, "grenade"), ownGrenade),
                "HE grenade event was not broadcast");
        shopper->getObject3D().setPosition(Vector3f{ownGrenade.endX, 192.0f, ownGrenade.endZ});
        const auto killsBeforeSelfDeath = room->getPlayerKills(10);
        const auto deathsBeforeSelfDeath = room->getPlayerDeaths(10);
        room->damagePlayer(10, 40.0f);
        Registry::update(nx3d::economy::kGrenadeFuseSeconds - 0.05f);
        Registry::update(0.06f);
        nx3d::economy::Snapshot selfDeathAmmo;
        require(room->getPlayerHealth(10) == 0.0f,
                "Own HE grenade did not kill the injured owner");
        require(room->getPlayerKills(10) == killsBeforeSelfDeath &&
                        room->getPlayerDeaths(10) == deathsBeforeSelfDeath + 1,
                "Self-kill changed kill credit or missed a death");
        require(nx3d::economy::decode(latestServerEvent(shooter, "economy"), selfDeathAmmo) &&
                        selfDeathAmmo.effect == "ammo",
                "Self-kill did not send a full-ammo snapshot");

        nx3d::server::gamemode::GunGameMode gunGame;
        int newGunGameMatches = 0;
        gunGame.setNewMatchHandler([&](server::Room&) { ++newGunGameMatches; });
        gunGame.onTeamSelected(*room, 10);
        gunGame.onTeamSelected(*room, 20);
        gunGame.update(*room, nx3d::match_start::kSeconds);
        server::ClientStorage::getClientById(10)->setUsername("Mägi 🚀");
        require(gunGame.weaponForSlot(10, 1) == "glock" &&
                        gunGame.weaponForSlot(10, 2).empty() &&
                        gunGame.weaponForSlot(10, 3).empty(),
                "Gun Game did not issue its first weapon");
        require(!gunGame.onAction(*room, 10, 10) &&
                        !gunGame.pickupWeapon(*room, 10, 1, "ak47"),
                "Gun Game allowed purchases or pickups to skip progression");
        require(nx3d::gungame::weaponForKills(1) == "deagle" &&
                        nx3d::gungame::weaponForKills(5) == "m60" &&
                        nx3d::gungame::weaponForKills(6) == "awp" &&
                        nx3d::gungame::weaponForKills(7) == "shotgun" &&
                        nx3d::gungame::weaponForKills(8) == "launcher" &&
                        nx3d::gungame::weaponForKills(9) == "knife",
                "Gun Game weapon stages are out of order");
        for (int kill = 1; kill <= nx3d::gungame::kKillsToWin; ++kill)
        {
            if (nx3d::gungame::weaponForKills(kill - 1) == "launcher")
            {
                gunGame.onPlayerDeath(*room, 10, 20);
                require(gunGame.weaponForSlot(10, 1) == "launcher",
                        "A shotgun multikill skipped the launcher stage");
            }
            if (kill == nx3d::gungame::kKillsToWin)
            {
                gunGame.onAcceptedShot(10, "launcher");
                gunGame.onPlayerDeath(*room, 10, 20);
                require(gunGame.canDamage(10, 20),
                        "Launcher splash won Gun Game without a knife kill");
            }
            gunGame.onAcceptedShot(10, std::string(nx3d::gungame::weaponForKills(kill - 1)));
            gunGame.onPlayerDeath(*room, 10, 20);
            if (kill == 1)
            {
                gunGame.update(*room, 2.1f);
                require(gunGame.weaponForSlot(20, 1) == "glock",
                        "Gun Game victim lost their stage on respawn");
            }
            const auto stageSlot = nx3d::gungame::weaponForKills(kill) == "knife" ? 3 : 1;
            require(gunGame.weaponForSlot(10, stageSlot) ==
                            nx3d::gungame::weaponForKills(kill),
                    "Gun Game weapon did not advance after a kill");
        }
        require(!gunGame.canDamage(10, 20),
                "Gun Game continued after the knife kill");
        std::vector<nx3d::gungame::Standing> tiedStandings{
                {40, 2, "fourth"}, {30, 4, "third"},
                {10, 4, "first"}, {20, 1, "second"}};
        nx3d::gungame::rankStandings(tiedStandings);
        require(tiedStandings[0].id == 10 && tiedStandings[1].id == 30 &&
                        tiedStandings[2].id == 40 && tiedStandings[3].id == 20,
                "Gun Game results were not ranked by kills with stable ties");
        nx3d::gungame::Result finalResult;
        require(nx3d::gungame::decodeResult(latestServerEvent(shooter, "gungame_result"),
                                            finalResult) &&
                        finalResult.winner == 10 && finalResult.standings.size() == 2 &&
                        finalResult.standings[0].id == 10 &&
                        finalResult.standings[0].username == "Mägi 🚀" &&
                        finalResult.standings[0].kills == nx3d::gungame::kKillsToWin &&
                        finalResult.standings[1].id == 20,
                "Gun Game did not publish the ranked final result");
        gunGame.update(*room, 14.0f);
        int countdown = 0;
        require(!gunGame.canDamage(10, 20) &&
                        nx3d::gungame::decodeCountdown(latestServerEvent(shooter, "gungame_countdown"),
                                                       countdown) && countdown == 1 &&
                        nx3d::gungame::decodeCountdown(latestServerEvent(victim, "gungame_countdown"),
                                                       countdown) && countdown == 1,
                "Gun Game countdown was not sent to every player");
        gunGame.update(*room, 1.0f);
        require(!gunGame.canDamage(10, 20) &&
                        newGunGameMatches == 1 &&
                        gunGame.weaponForSlot(10, 1) == "glock" &&
                        gunGame.weaponForSlot(20, 1) == "glock" &&
                        room->getPlayerKills(10) == 0 &&
                        room->getPlayerDeaths(20) == 0 &&
                        room->getPlayerHealth(20) == 100.0f,
                "Gun Game did not spawn players into the countdown after results");
        require(nx3d::match_start::decode(latestServerEvent(shooter, nx3d::match_start::kEvent),
                                          matchStartMilliseconds) &&
                        matchStartMilliseconds == nx3d::match_start::kMilliseconds,
                "Gun Game rematch did not announce the countdown");
        gunGame.update(*room, nx3d::match_start::kSeconds);
        require(gunGame.canDamage(10, 20), "Gun Game rematch stayed frozen after the countdown");

        // Exercise a real Gun Game shot through the room command. The starter
        // Glock occupies primary slot 1 even though it is normally a sidearm.
        Registry::assignRoom(*room, nx3d::GameMode::gungame);
        room->setPlayerTeam(10, "");
        room->setPlayerTeam(20, "");
        require(!room->trySelectTeam(10, "Counter Terrorist"),
                "Gun Game accepted a client-selected character");
        Registry::update(0.01f);
        for (auto id : {10, 20})
            require(room->getPlayerTeam(id) == "Terrorist" ||
                            room->getPlayerTeam(id) == "Counter Terrorist",
                    "Gun Game did not assign a character automatically");
        require(!room->canDamage(10, 20), "Gun Game accepted damage during its first countdown");
        Registry::update(nx3d::match_start::kSeconds);
        room->setPlayerTeam(20, room->getPlayerTeam(10));
        require(room->canDamage(10, 20),
                "Gun Game blocked damage against the same character model");
        std::array<bool, 3> seenSpawnCategory{};
        std::size_t previousSpawn = nx3d::economy::kGunGameSpawnCount;
        for (int spawn = 0; spawn < 200; ++spawn)
        {
            room->spawnPlayer(20);
            const auto position = fallingPlayer->getObject3D().getPosition();
            std::size_t matched = nx3d::economy::kGunGameSpawnCount;
            for (std::size_t index = 0; index < nx3d::economy::kGunGameSpawnCount; ++index)
            {
                const auto point = nx3d::economy::gunGameSpawn(false, index);
                if (position.x == point.x && position.y == point.y && position.z == point.z)
                {
                    matched = index;
                    break;
                }
            }
            require(matched < nx3d::economy::kGunGameSpawnCount && matched != previousSpawn,
                    "Gun Game spawn was outside the pool or repeated immediately");
            seenSpawnCategory[matched < nx3d::economy::kCtSpawns.size() ? 0 :
                              matched < nx3d::economy::kCtSpawns.size() +
                                        nx3d::economy::kTSpawns.size() ? 1 : 2] = true;
            previousSpawn = matched;
        }
        require(std::all_of(seenSpawnCategory.begin(), seenSpawnCategory.end(),
                            [](bool seen) { return seen; }),
                "Gun Game did not use all three spawn categories");
        room->resetPlayerHealth(20);
        shopper->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
        shooter.consumeDamageEvents();
        victim.consumeDamageEvents();
        const auto gunGameKills = room->getPlayerKills(10);
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success &&
                        room->getPlayerHealth(20) < 100.0f,
                "Gun Game starter weapon did not damage an opponent using the same character model");
        auto gunGameDamage = victim.consumeDamageEvents();
        require(gunGameDamage.size() == 1 && gunGameDamage.front().damage == 100.0f,
                "Glock headshot did not deal 100 damage");
        const auto glockKill = latestServerEvent(victim, "kill_feed");
        require(glockKill == latestServerEvent(shooter, "kill_feed") &&
                        nx3d::kill_feed::decode(glockKill, kill) && kill.killerId == 10 &&
                        kill.killer == "Mägi 🚀" && kill.victimId == 20 && kill.victim == "player_20" &&
                        kill.weapon == "glock" && kill.headshot,
                "Gun Game did not announce the killing weapon and both names to the room");
        for (int kill = 1; kill <= 3; ++kill)
        {
            for (int shot = 0; shot < 5 && room->getPlayerHealth(20) > 0.0f; ++shot)
                require(sendAsShooter(client::Packet::Room::Player3D::fire(
                                shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                                server::CommandResult::success,
                        "Gun Game kill shot was rejected");
            require(room->getPlayerHealth(20) == 0.0f,
                    "Gun Game starter weapon could not kill an opponent");
            if (kill >= 2)
            {
                gunGameDamage = victim.consumeDamageEvents();
                require(gunGameDamage.size() == 1 && gunGameDamage.front().damage == 100.0f,
                        kill == 2 ? "Desert Eagle headshot did not deal 100 damage" :
                                    "MP5 headshot did not deal 100 damage");
            }
            require(room->getPlayerKills(10) == gunGameKills + kill,
                    "Gun Game kill did not reach the leaderboard");
            if (kill < 3)
            {
                Registry::update(2.1f);
                require(room->getPlayerHealth(20) == 100.0f,
                        "Gun Game victim did not respawn");
                fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 764.0f});
            }
        }
        nx3d::economy::Snapshot gunGameStage;
        require(nx3d::economy::decode(latestServerEvent(shooter, "economy"),
                                      gunGameStage) && gunGameStage.primary == "ak47" &&
                        gunGameStage.secondary.empty(),
                "Gun Game kills did not advance the shooter after each kill");
        room->setPlayerTeam(20, "Terrorist");
        room->resetPlayerHealth(20);
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 700.0f});
        require(sendAsShooter(client::Packet::Room::Player3D::fire(
                        shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                        server::CommandResult::success &&
                        room->getPlayerHealth(20) < 100.0f,
                "Gun Game blocked damage between players on the same selected side");
        gunGameDamage = victim.consumeDamageEvents();
        require(gunGameDamage.size() == 1 && gunGameDamage.front().damage == 200.0f,
                "AK-47 headshot did not deal 200 damage");

        auto fireGunGamePrimary = [&]
        {
            require(sendAsShooter(client::Packet::Room::Player3D::fire(
                            shooter, Vector3f{0.0f, 0.0f, -1.0f}, 1)) ==
                            server::CommandResult::success,
                    "Gun Game primary weapon shot command failed");
        };
        for (const auto* nextStage : {"m60", "awp", "shotgun", "launcher"})
        {
            room->resetPlayerHealth(20);
            const float targetHeight = std::string_view(nextStage) == "launcher" ? 215.0f : 192.0f;
            fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, targetHeight, 700.0f});
            for (int shot = 0; shot < 3 && room->getPlayerHealth(20) > 0.0f; ++shot)
                fireGunGamePrimary();
            require(room->getPlayerHealth(20) == 0.0f &&
                            nx3d::economy::decode(latestServerEvent(shooter, "economy"),
                                                  gunGameStage) && gunGameStage.primary == nextStage,
                    "Gun Game did not advance to the next primary weapon");
        }

        room->resetPlayerHealth(20);
        fallingPlayer->getObject3D().setPosition(Vector3f{-592.0f, 192.0f, 664.0f});
        victim.consumeDamageEvents();
        victim.consumeServerRoomEvents();
        for (int shot = 0; shot < 7; ++shot)
            fireGunGamePrimary();
        const auto unlimitedLauncherEvents = victim.consumeServerRoomEvents();
        require(std::count_if(unlimitedLauncherEvents.begin(), unlimitedLauncherEvents.end(),
                              [](const auto& event) { return event.event == "launcher"; }) == 7,
                "Gun Game launcher ran out of ammo");
        Registry::update(1.0f);
        gunGameDamage = victim.consumeDamageEvents();
        require(room->getPlayerHealth(20) == 0.0f &&
                        std::any_of(gunGameDamage.begin(), gunGameDamage.end(), [](const auto& hit)
                                    { return hit.target_id == 20 && hit.damage > 100.0f; }),
                "Gun Game launcher did not kill a full-health opponent with one blast");
        const auto blastEvents = victim.consumeServerRoomEvents();
        int launcherKills = 0;
        for (const auto& event : blastEvents)
        {
            if (event.event != nx3d::kill_feed::kEvent)
                continue;
            require(event.payload.is_string() && nx3d::kill_feed::decode(event.payload.as_string(), kill) &&
                            kill.weapon == "launcher" && kill.killerId == 10 && !kill.headshot,
                    "Launcher blast was announced with the wrong kill feed details");
            if (kill.victimId == 20)
                ++launcherKills;
        }
        require(launcherKills == 1, "A victim was announced more or less than once for the launcher kill");
        require(nx3d::economy::decode(latestServerEvent(shooter, "economy"), gunGameStage) &&
                        gunGameStage.weapon == "knife",
                "Gun Game launcher kill did not advance to the knife");
        Registry::clear();
        server::RoomStorage::setClientCreationHandler({});
        server::RoomStorage::clear();
        server::ClientStorage::clear();
        std::cout << "100 death/respawn cycles passed for both clients\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
