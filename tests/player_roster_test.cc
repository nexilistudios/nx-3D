#include <client/ui/leaderboard_entry.hh>
#include <server/gamemode/game_mode_registry.hh>
#include <shared/brush_map.hh>

#include <nexilis/client/client_api.hh>
#include <nexilis/command_type.hh>
#include <nexilis/room_command_type.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/server/command/command.hh>
#include <nexilis/server/command/commands.hh>
#include <nexilis/server/room_storage.hh>

#include <boost/json/parse.hpp>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace
{
using namespace nexilis;
using Registry = nx3d::server::gamemode::GameModeRegistry;
constexpr uint64_t kRoomId = 777;
constexpr uint64_t kFirstId = 10;
constexpr uint64_t kSecondId = 20;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

class TestProtocol : public NXProtocol
{
public:
    void start() override
    {
    }
    void stop() override
    {
    }
    Type getType() override
    {
        return Type::BOOST_TCP_SERVER;
    }
};

struct Fixture
{
    client::ClientConfig config;
    client::ClientAPI api{config};
    TestProtocol protocol;
    std::shared_ptr<server::Room> room;
    std::shared_ptr<server::User> first;
    std::shared_ptr<server::User> second;
    std::unordered_map<uint64_t, nx3d::client::ui::LeaderboardEntry> players;
    std::function<void(const boost::json::object&)> beforeDelivery;
    uint64_t receiverId;
    uint64_t remoteId;

    explicit Fixture(nx3d::GameMode mode)
        : receiverId(mode == nx3d::GameMode::gungame ? kSecondId : kFirstId),
          remoteId(mode == nx3d::GameMode::gungame ? kFirstId : kSecondId)
    {
        api.setClientId(receiverId);
        require(server::RoomStorage::add(server::Room(RoomData(
                        kFirstId, std::string(nx3d::kShipmentRoomName), kRoomId))),
                "Could not create test room");
        room = server::RoomStorage::getRoomById(kRoomId);
        Registry::assignRoom(*room, mode);
        deliver(server::Command::clientMessageData(CommandType::room, "management", 0,
                                                   {{"action", "create"}, {"room_id", kRoomId}, {"client_id", kFirstId}, {"room_name", "test"}, {"room_context", 1}}));

        first = std::make_shared<server::User>(kFirstId, "127.0.0.1");
        second = std::make_shared<server::User>(kSecondId, "127.0.0.2");
        for (auto& user : {first, second})
        {
            user->setUsername("player_" + std::to_string(user->getId()));
            require(server::ClientStorage::add(user), "Could not register test user");
            room->addAdmittedUser(user->getId());
            if (mode != nx3d::GameMode::gungame || user == first)
            {
                user->setRoomId(kRoomId);
                require(room->tryJoinRoom(user->getId()), "Could not join test room");
                deliver(server::Command::clientMessageData(CommandType::room, "management", 0,
                                                           {{"action", "join"}, {"room_id", kRoomId}, {"client_id", user->getId()}}));
            }
            if (user->getId() == receiverId)
                user->setBoostTCPSend([this](const nx_data& bytes)
                                      {
                    // Interrupt publication after serialization, reproducing a
                    // competing server thread sending a newer roster first.
                    if (beforeDelivery)
                        beforeDelivery(boost::json::parse(
                                std::string(bytes.begin(), bytes.end())).as_object());
                    deliver(bytes); });
            else
                user->setBoostTCPSend([](const nx_data&) {});
        }
    }

    ~Fixture()
    {
        Registry::clear();
        server::RoomStorage::clear();
        server::ClientStorage::clear();
    }

    void deliver(const nx_data& bytes)
    {
        require(api.readMessage(bytes) == client::ReadResult::success,
                "Client rejected a server message");
    }

    void selectTeam(server::User& user, const std::string& team, uint64_t messageId)
    {
        nx_data data{static_cast<uint8_t>(CommandType::room),
                     static_cast<uint8_t>(RoomCommandType::Root::player_3D),
                     static_cast<uint8_t>(RoomCommandType::PlayerType::set_team)};
        data.insert(data.end(), team.begin(), team.end());
        require(server::ServerImpl::room_player3d_setTeam(
                        server::DefaultArgs(user, protocol, data, messageId)) ==
                        server::CommandResult::success,
                "Server rejected team selection");
    }

    void mergeEvents()
    {
        for (const auto& event : api.consumeLeaderboardEvents())
            for (const auto& entry : event.entries)
                nx3d::client::ui::mergeLeaderboardEntry(players,
                                                        {entry.id, entry.username, entry.team, entry.kills, entry.deaths});
    }

    void verifyDelayedRoster()
    {
        bool sawTeam = false;
        bool sawStaleTeam = false;
        for (const auto& event : api.consumeLeaderboardEvents())
            for (const auto& entry : event.entries)
            {
                if (entry.id == remoteId)
                {
                    sawStaleTeam |= sawTeam && entry.team.empty();
                    sawTeam |= !entry.team.empty();
                }
                nx3d::client::ui::mergeLeaderboardEntry(players,
                                                        {entry.id, entry.username, entry.team, entry.kills, entry.deaths});
            }
        require(sawStaleTeam, "Test did not deliver an empty roster after a team assignment");
        require(!players.at(remoteId).team.empty() &&
                        players.at(remoteId).team == room->getPlayerTeam(remoteId),
                "Late startup roster hid a player with an assigned team");

        room->broadcastToAll(server::Command::clientMessageData(CommandType::room, "player_3D", 0,
                                                                {{"action", "position"}, {"room_id", kRoomId}, {"client_id", remoteId}, {"x", 100.0}, {"y", 64.0}, {"z", 200.0}}));
        const auto remote = api.getRemotePlayersSnapshot(kRoomId, receiverId);
        require(remote.size() == 1 && remote[0].id == remoteId &&
                        remote[0].x == 100.0f && remote[0].y == 64.0f && remote[0].z == 200.0f,
                "Remote position updates were lost during startup");
    }

    void publishRoster()
    {
        room->broadcastToAll(server::Command::createRoomLeaderboardCommand(kRoomId, *first,
                                                                           server::Command::playerStatsEntries(*room, room->getClients()), 0));
        mergeEvents();
    }

    void verifyLaterUpdates()
    {
        const auto changedTeam = room->getPlayerTeam(remoteId) == "Terrorist"
                                         ? "Counter Terrorist"
                                         : "Terrorist";
        room->setPlayerTeam(remoteId, changedTeam);
        room->recordKill(remoteId, receiverId);
        publishRoster();
        require(players.at(remoteId).team == changedTeam && players.at(remoteId).kills == 1,
                "Valid team or score update was rejected");
        room->resetPlayerStats();
        publishRoster();
        require(players.at(remoteId).kills == 0 && players.at(receiverId).deaths == 0,
                "New match could not reset the scoreboard");
    }
};

void gunGameStartup()
{
    Fixture fixture(nx3d::GameMode::gungame);
    bool interrupted = false;
    fixture.beforeDelivery = [&](const boost::json::object& message)
    {
        if (!interrupted && message.contains("entries"))
        {
            interrupted = true;
            Registry::update(1.0f / 90.0f);
        }
    };
    nx_data join{static_cast<uint8_t>(CommandType::room),
                 static_cast<uint8_t>(RoomCommandType::Root::management),
                 static_cast<uint8_t>(RoomCommandType::Management::join)};
    const auto roomBytes = Util::convertToByteVector(kRoomId);
    join.insert(join.end(), roomBytes.begin(), roomBytes.end());
    require(server::ServerImpl::room_management_join(
                    server::DefaultArgs(*fixture.second, fixture.protocol, join, 101)) ==
                    server::CommandResult::success,
            "Gun Game join failed");
    fixture.verifyDelayedRoster();
    fixture.verifyLaterUpdates();
}

void concurrentTeamSelection(nx3d::GameMode mode)
{
    Fixture fixture(mode);
    bool interrupted = false;
    fixture.beforeDelivery = [&](const boost::json::object& message)
    {
        if (!interrupted && Util::toUint64(message.at("callback")) == 101)
        {
            interrupted = true;
            fixture.selectTeam(*fixture.second, "Counter Terrorist", 102);
        }
    };
    fixture.selectTeam(*fixture.first, "Terrorist", 101);
    fixture.verifyDelayedRoster();
    fixture.verifyLaterUpdates();
}
} // namespace

int main()
{
    try
    {
        gunGameStartup();
        concurrentTeamSelection(nx3d::GameMode::deathmatch);
        concurrentTeamSelection(nx3d::GameMode::bomb);
        std::cout << "Startup roster checks passed for Gun Game, Deathmatch and Bomb\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
