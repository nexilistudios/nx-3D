// Starts the game server in-process the way single player does, connects a
// client over loopback, and checks that it sees the default rooms, that bots
// join, move, and fight while the client is in a room and leave with it, and
// that shutdown completes.
#include <server/host.hh>

#include <shared/brush_map.hh>
#include <shared/match_start.hh>

#include <nexilis/client/client_api.hh>
#include <nexilis/client/create_client_config.hh>
#include <nexilis/client/packet.hh>
#include <nexilis/ports.hh>
#include <nexilis/protocol_manager.hh>
#include <nexilis/server/client_storage.hh>
#include <nexilis/tcp_client.hh>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <algorithm>
#include <cmath>

#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

template <typename Condition>
bool waitFor(Condition condition, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

nexilis::client::ClientConfig localConfig(const std::string& password)
{
    auto config = nexilis::client::createClientConfig("127.0.0.1", password, "nx3d-test", password);
    config.setTls(false);
    return config;
}
} // namespace

int main()
{
    using packet = nexilis::client::Packet;
    using nexilis::client::ProtocolStatus;

    uint16_t tcpPort;
    {
        boost::asio::io_context context;
        boost::asio::ip::tcp::acceptor acceptor(context, {boost::asio::ip::tcp::v4(), 0});
        tcpPort = acceptor.local_endpoint().port();
    }
    nexilis::Ports::setBoostTCPPort(tcpPort);
    nexilis::Ports::setBoostTCPSessionPort(0);
    nexilis::Ports::setBoostUDPPort(0);

    nx3d::server::HostOptions options;
    options.password = "local-test";
    options.botsPerRoom = 3;
    nx3d::server::Host host(options);
    require(host.udpPort() != 0, "Host did not pick a UDP port");

    nexilis::ProtocolManager protocols;
    nexilis::client::ClientAPI api(localConfig(options.password));
    auto tcp = protocols.createProtocol<nexilis::TCPClient>(api);

    // The listener thread may not be accepting yet; retry like the client does.
    require(waitFor([&]
                    {
                        tcp.start();
                        if (tcp.getProtocolStatus() != ProtocolStatus::error)
                            return true;
                        tcp.stop();
                        api = nexilis::client::ClientAPI(localConfig(options.password));
                        tcp = protocols.createProtocol<nexilis::TCPClient>(api);
                        return false;
                    },
                    std::chrono::seconds(3)),
            "Client could not connect to the local host");

    tcp.sendMessage(packet::Get::General::clientId(api));
    require(waitFor([&] { return api.isInitialized(); }, std::chrono::seconds(3)),
            "Client was not initialized");

    require(waitFor([&]
                    {
                        tcp.sendMessage(packet::Get::Info::rooms(api));
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                        return api.getActiveRooms().size() >= 3;
                    },
                    std::chrono::seconds(5)),
            "Client did not see the default rooms");

    const auto rooms = api.getActiveRooms();
    const auto room = std::find_if(rooms.begin(), rooms.end(), [](const auto& candidate)
                                   { return candidate.getName() == nx3d::kShipmentRoomName; });
    require(room != rooms.end(), "Shipment room missing");
    const uint64_t roomId = room->getId();
    tcp.sendMessage(packet::Room::Management::join(api, roomId));
    require(waitFor([&] { return api.clientInRoom(); }, std::chrono::seconds(3)),
            "Client could not join the room");
    tcp.sendMessage(packet::Room::Player3D::setTeam(api, "Counter Terrorist"));

    const uint64_t myId = api.getClientId();
    require(waitFor([&] { return api.getRemotePlayersSnapshot(roomId, myId).size() >= 3; },
                    std::chrono::seconds(3)),
            "Bots did not join the room");
    const auto start = api.getRemotePlayersSnapshot(roomId, myId);
    require(waitFor([&]
                    {
                        for (const auto& now : api.getRemotePlayersSnapshot(roomId, myId))
                            for (const auto& before : start)
                                if (now.id == before.id &&
                                    std::hypot(now.x - before.x, now.z - before.z) > 50.0f)
                                    return true;
                        return false;
                    },
                    // Bots stay frozen during the match start countdown.
                    std::chrono::milliseconds(nx3d::match_start::kMilliseconds) + std::chrono::seconds(5)),
            "Bots did not move");
    require(waitFor([&]
                    {
                        const auto events = api.consumeDamageEvents();
                        return std::any_of(events.begin(), events.end(), [&](const auto& event)
                                           { return event.shooter_id != 0 && event.shooter_id != myId; });
                    },
                    std::chrono::seconds(30)),
            "Bots never dealt damage");

    tcp.sendMessage(packet::Room::Management::leave(api));
    require(waitFor([] { return nexilis::server::ClientStorage::getAllClients().size() == 1; },
                    std::chrono::seconds(3)),
            "Bots stayed after the client left the room");

    tcp.stop();
    auto stopped = std::async(std::launch::async, [&] { host.stop(); });
    if (stopped.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
    {
        std::cerr << "Host did not stop" << std::endl;
        std::_Exit(1);
    }
    stopped.get();
    return 0;
}
