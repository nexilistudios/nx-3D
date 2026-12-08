#ifndef NX3D_SERVER_HOST_HH
#define NX3D_SERVER_HOST_HH

#include <server/gun/gun_manager.hh>

#include <nexilis/server/authentication_mode.hh>
#include <nexilis/server/protocol/nxboost/tcp_server.hh>
#include <nexilis/server/protocol/nxboost/udp_server.hh>
#include <nexilis/server/server_config.hh>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

namespace nx3d::server
{

struct HostOptions
{
    nexilis::server::AuthenticationMode authenticationMode =
            nexilis::server::AuthenticationMode::password_protected;
    /// Shared join credential in password-protected mode.
    std::string password = "password";
    /// PEM identity used in TLS mode.
    std::string tlsCertificatePem;
    std::string tlsPrivateKeyPem;
    /// Bots that join each room while people are in it.
    std::size_t botsPerRoom = 0;
};

/// The game server: default rooms, network listeners, and the authority tick.
/// The dedicated server runs one per process; the client runs one for single
/// player. Listening ports are read from nexilis::Ports on construction, and a
/// UDP port of 0 picks a free one (see udpPort()).
class Host
{
public:
    explicit Host(const HostOptions& options);
    ~Host();

    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    /// Stop the authority tick and close the listeners. Safe to call twice.
    void stop();

    uint16_t udpPort() const { return m_udpServer.getPort(); }
    const gun::GunManager& guns() const { return m_gunManager; }

private:
    nexilis::server::ServerConfig m_config;
    nexilis::server::nxboost::TCPServer m_tcpServer;
    nexilis::server::nxboost::UDPServer m_udpServer;
    gun::GunManager m_gunManager;
    std::atomic<bool> m_running{true};
    std::thread m_runtime;
};

} // namespace nx3d::server

#endif
