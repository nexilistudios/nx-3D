#include <server/gamemode/game_mode_registry.hh>
#include <shared/ammunition.hh>
#include <shared/brush_map.hh>
#include <shared/player_rules.hh>

#include <nexilis/client/packet.hh>
#include <nexilis/command_type.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/server/command/command.hh>
#include <nexilis/server/room_storage.hh>

#include <boost/json/value.hpp>

#include <iostream>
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
        constexpr uint64_t roomId = 901;
        client::ClientConfig config;
        client::ClientAPI shooter(config), victim(config);
        shooter.setClientId(10);
        victim.setClientId(20);
        auto addUser = [](uint64_t id, client::ClientAPI& api)
        {
            auto user = std::make_unique<server::User>(id, "127.0.0.1");
            user->setRoomId(roomId);
            user->setUsername("player_" + std::to_string(id));
            user->setBoostTCPSend([&api](const nx_data& data)
                                  { require(api.readMessage(data) == client::ReadResult::success,
                                            "Client rejected a server message"); });
            server::ClientStorage::add(std::move(user));
        };
        // Prime the client APIs with room creation message.
        require(shooter.readMessage(server::Command::clientMessageData(
                        CommandType::room, "management", 0,
                        {{"action", "create"}, {"room_id", roomId}, {"client_id", 10}, {"room_name", "Shipment DM"}, {"room_context", 1}})) ==
                        client::ReadResult::success,
                "Test client could not join room messages");
        require(victim.readMessage(server::Command::clientMessageData(
                        CommandType::room, "management", 0,
                        {{"action", "create"}, {"room_id", roomId}, {"client_id", 20}, {"room_name", "Shipment DM"}, {"room_context", 1}})) ==
                        client::ReadResult::success,
                "Test client could not join room messages");
        addUser(10, shooter);
        addUser(20, victim);
        server::RoomStorage::add(server::Room(RoomData(
                10, std::string(nx3d::kShipmentRoomName), roomId)));
        auto room = server::RoomStorage::getRoomById(roomId);
        Registry::assignRoom(*room, nx3d::GameMode::deathmatch);
        room->joinRoom(10);
        room->joinRoom(20);
        // Register join messages with client APIs.
        auto announce = [roomId](client::ClientAPI& api, uint64_t id)
        {
            require(api.readMessage(server::Command::clientMessageData(
                            CommandType::room, "management", 0,
                            {{"action", "join"}, {"room_id", roomId}, {"client_id", id}, {"username", boost::json::value("player_" + std::to_string(id))}})) ==
                            client::ReadResult::success,
                    "Test client could not register room player");
        };
        for (auto* api : {&shooter, &victim})
        {
            announce(*api, 10);
            announce(*api, 20);
        }
        room->setPlayerTeam(10, "Terrorist");
        room->setPlayerTeam(20, "Counter Terrorist");
        Registry::update(nx3d::match_start::kSeconds);
        require(room->canDamage(10, 20), "Deathmatch countdown did not unlock combat");

        server::ServerConfig settings;
        settings.getGameplayLimits().setMaxShootingRate(0.0f);
        settings.getGameplayLimits().setMaxDamagePerShot(nx3d::kMaxDamagePerShot);
        server::GameplayLimits::_initialize(settings.getGameplayLimits());
        server::Command command(settings);
        TestProtocol protocol;
        auto sendAsShooter = [&](const nx_data& packet)
        {
            nx_data payload(packet.begin() + 16, packet.end());
            return command.read(payload, *server::ClientStorage::getClientById(10), protocol, 1);
        };
        auto shooterUser = server::ClientStorage::getClientById(10);
        auto victimUser = server::ClientStorage::getClientById(20);
        const Vector3f aim{1.0f, 0.0f, 0.0f};

        // A level ray in the open corridor between two shipping containers.
        shooterUser->getObject3D().setPosition({-580.0f, 76.0f, -555.0f});
        victimUser->getObject3D().setPosition({-540.0f, 76.0f, -555.0f});
        const float healthBefore = room->getPlayerHealth(20);
        require(sendAsShooter(client::Packet::Room::Player3D::fire(shooter, aim, 2)) ==
                        server::CommandResult::success,
                "Clear server-authoritative shot was rejected");
        std::cerr << "DEBUG health " << room->getPlayerHealth(20) << " before " << healthBefore
                  << " shooter room " << shooterUser->getRoomId() << " room " << room->getId()
                  << " weapon " << room->getPlayerTeam(10) << "\n";
        require(room->getPlayerHealth(20) < healthBefore,
                "Clear server-authoritative shot did not damage the target");

        // The same aim through a container now crosses map cover. The origin
        // comes from the shooter's server position, so moving it behind the
        // container must not let the client hit the player on the far side.
        room->resetPlayerHealth(20);
        shooterUser->getObject3D().setPosition({-650.0f, 76.0f, -555.0f});
        victimUser->getObject3D().setPosition({-580.0f, 76.0f, -555.0f});
        require(sendAsShooter(client::Packet::Room::Player3D::fire(shooter, aim, 2)) ==
                        server::CommandResult::invalid_input,
                "Shot through server-owned cover was accepted");
        require(room->getPlayerHealth(20) == healthBefore,
                "Shot through server-owned cover damaged the target");

        // Moving back into the corridor makes the identical packets legal.
        shooterUser->getObject3D().setPosition({-580.0f, 76.0f, -555.0f});
        victimUser->getObject3D().setPosition({-540.0f, 76.0f, -555.0f});
        require(sendAsShooter(client::Packet::Room::Player3D::fire(shooter, aim, 2)) ==
                                server::CommandResult::success &&
                        room->getPlayerHealth(20) < healthBefore,
                "Shot from the cleared server-owned origin was rejected");

        // The legacy target/damage packet still cannot choose the victim.
        room->resetPlayerHealth(20);
        require(sendAsShooter(client::Packet::Room::Player3D::shoot(shooter, 20, 35.0f)) ==
                                server::CommandResult::invalid_input &&
                        room->getPlayerHealth(20) == healthBefore,
                "Client-supplied hit and damage bypassed server hit resolution");

        Registry::clear();
        server::RoomStorage::clear();
        server::ClientStorage::clear();
        std::cout << "server-authoritative shot occlusion passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
