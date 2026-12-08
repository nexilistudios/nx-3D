#include <server/host.hh>

#include <nexilis/room_data.hh>
#include <nexilis/server/room_storage.hh>
#include <nexilis/server/runtime.hh>
#include <nexilis/util.hh>

#include <server/gamemode/game_mode_registry.hh>
#include <server/room_admission.hh>
#include <server/room_policy.hh>

#include <shared/brush_map.hh>
#include <shared/gamemode.hh>
#include <shared/player_rules.hh>

#include <chrono>
#include <functional>

namespace nx3d::server
{

namespace
{

using namespace nexilis::server;
namespace gamemode = nx3d::server::gamemode;

ServerConfig makeConfig(const HostOptions& options)
{
    ServerConfig config;
    config.setMode(options.authenticationMode);
    if (options.authenticationMode != AuthenticationMode::tls)
        config.setTls(false);
    if (options.authenticationMode == AuthenticationMode::password_protected)
    {
        config.setPassphrase(options.password);
        // Each client has a fresh account ID; the shared password is its credential.
        config.setAccountAuthenticator([password = options.password](std::string_view account, std::string_view credential)
                                       { return !account.empty() && credential == password; });
    }
    if (options.authenticationMode == AuthenticationMode::tls)
        config.setTlsIdentity(options.tlsCertificatePem, options.tlsPrivateKeyPem);
    config.setRootPassword("root");
    // Leave room for movement plus firing, audio, and menu commands without
    // relaxing the server's separate movement-speed validation.
    config.setMaxCommandRate(180.0f);
    auto& limits = config.getGameplayLimits();
    limits.setMaxHorizontalPosition(nx3d::kMaxHorizontalPosition);
    limits.setMinHeight(nx3d::kMinPlayerHeight);
    limits.setMaxHeight(nx3d::kMaxPlayerHeight);
    limits.setMaxMovementSpeed(nx3d::kMaxMovementSpeed);
    limits.setMaxShootingRate(nx3d::kMaxShootingRate);
    limits.setMaxDamagePerShot(nx3d::kMaxDamagePerShot);
    return config;
}

/// Create a room with the given display name and game mode.
void addRoom(std::string_view name, nx3d::GameMode mode)
{
    auto room = Room(nexilis::RoomData(0, std::string(name), nexilis::Util::getRandomUint64()));
    const auto roomId = room.getId();
    RoomStorage::add(std::move(room));
    gamemode::GameModeRegistry::assignRoom(*RoomStorage::getRoomById(roomId), mode);
}

} // namespace

Host::Host(const HostOptions& options)
    : m_config(makeConfig(options)),
      m_tcpServer(m_config),
      m_udpServer(m_config)
{
    gamemode::GameModeRegistry::setBotsPerRoom(options.botsPerRoom);

    // Room names are advertised to clients and identify the bundled map to load.
    addRoom(nx3d::kShipmentRoomName, nx3d::GameMode::deathmatch);
    addRoom(nx3d::kDust2RoomName, nx3d::GameMode::bomb);
    addRoom(nx3d::kShipmentGunGameRoomName, nx3d::GameMode::gungame);

    RoomStorage::setClientCreationHandler([](const User&, const nexilis::RoomData& data)
    {
        return nx3d::server::allowsClientRoomCreation(data);
    });
    RoomStorage::setCreateHandler([](Room& room)
    {
        gamemode::GameModeRegistry::assignRoom(room, nx3d::gameModeFromName(room.getName()));
        nx3d::server::admitConnectedClientsToRoom(room);
    });

    // UDP gameplay datagrams carry the per-session token MAC; movement uses
    // reliable TCP.
    m_tcpServer.start();
    m_udpServer.start();

    // clang-format off
    m_runtime = std::thread([this]()
    {
        auto lastTick = std::chrono::steady_clock::now();
        auto condition = [](size_t){ return true; };
        auto tick = std::function<bool()>([this, &lastTick]()
        {
            if (!m_running.load())
                return false;
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::chrono::duration<float>(now - lastTick).count();
            lastTick = now;
            nx3d::server::admitConnectedClientsToRooms();
            m_gunManager.update(dt);
            gamemode::GameModeRegistry::update(dt);
            return true;
        });
        nexilis::server::runtime(condition, tick, nx3d::kAuthorityTickRate);
    });
    // clang-format on
}

Host::~Host()
{
    stop();
}

void Host::stop()
{
    m_running.store(false);
    if (m_runtime.joinable())
        m_runtime.join();
    m_tcpServer.stop();
    m_udpServer.stop();
}

} // namespace nx3d::server
