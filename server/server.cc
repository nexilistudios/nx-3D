#include <nexilis/logger/log.hh>
#include <nexilis/ports.hh>

#include <nexilis/server/signal.hh>
#include <server/host.hh>
#include <server/tls_identity.hh>

#include <shared/network_auth.hh>
#include <shared/network_ports.hh>
#include <shared/network_tls.hh>

#include <exception>
#include <iostream>

int main(int argc, char* argv[])
{
    try
    {
        const auto ports = nx3d::parseNetworkPorts(argc, argv);
        nexilis::Ports::setBoostTCPPort(ports.tcp);
        nexilis::Ports::setBoostUDPPort(ports.udp);
        nexilis::Ports::setBoostTCPSessionPort(ports.tcpSession);
    }
    catch (const std::invalid_argument& error)
    {
        std::cerr << "Invalid network port: " << error.what() << std::endl;
        return 1;
    }

    nexilis::server::AuthenticationMode authenticationMode;
    nx3d::TlsOptions tlsOptions;
    try
    {
        authenticationMode = nx3d::parseAuthenticationMode(argc, argv);
        tlsOptions = nx3d::parseTlsOptions(argc, argv);
    }
    catch (const std::invalid_argument& error)
    {
        std::cerr << "Invalid server option: " << error.what() << std::endl;
        return 1;
    }

    nexilis::Log::startConsoleLogging(nexilis::logger::LogLevel::Info);

    using namespace nexilis::server;
    SignalHandler signal_handler;

    nx3d::server::HostOptions hostOptions;
    hostOptions.authenticationMode = authenticationMode;
    if (authenticationMode == AuthenticationMode::tls)
    {
        try
        {
            const auto identity = nx3d::server::loadOrCreateTlsIdentity(tlsOptions);
            hostOptions.tlsCertificatePem = identity.certificatePem;
            hostOptions.tlsPrivateKeyPem = identity.privateKeyPem;
            if (identity.generated)
                std::cout << "[TLS] Generated server identity at " << tlsOptions.certificatePath << std::endl;
            std::cout << "[TLS] Server public key pin: " << identity.publicKeySha256 << std::endl;
        }
        catch (const std::exception& error)
        {
            std::cerr << "Unable to configure TLS: " << error.what() << std::endl;
            return 1;
        }
    }

    nx3d::server::Host host(hostOptions);

    std::cout << "[Guns] Loaded " << host.guns().getDefs().size() << " gun definitions" << std::endl;
    for (auto& def : host.guns().getDefs())
        std::cout << "  - " << def.name << " (dmg:" << def.damage
                  << " rpm:" << def.fire_rate * 60.0f
                  << " mag:" << def.magazine_size << ")" << std::endl;

    std::cout << "Nx3D game server is running. Waiting for SIGINT or SIGTERM..."
              << std::endl;

    signal_handler.waitForShutdown();
    host.stop();
}
