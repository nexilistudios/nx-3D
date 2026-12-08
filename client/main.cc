#include <client/app/client_app.hh>

#include <nexilis/cmd_line_options.hh>
#include <nexilis/ports.hh>

#include <shared/network_ports.hh>
#include <shared/network_auth.hh>
#include <shared/network_tls.hh>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

int main(int argc, char* argv[])
{
    try
    {
        const auto ports = nx3d::parseNetworkPorts(argc, argv);
        nexilis::Ports::setBoostTCPPort(ports.tcp);
        nexilis::Ports::setBoostUDPPort(ports.udp);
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
        std::cerr << "Invalid client option: " << error.what() << std::endl;
        return 1;
    }

    // Parse --server and --username arguments
    nexilis::CmdLineOptions cmdLine(argc, argv);
    std::string serverAddress = cmdLine.getValue<std::string>("-server", "127.0.0.1");
    std::string username = cmdLine.getValue<std::string>("-username", "");

    const auto hasOption = [&](std::string_view option)
    { return std::any_of(argv + 1, argv + argc, [&](const char* arg)
                         { return std::string_view(arg) == option; }); };
    const bool editMap = hasOption("--map-editor");
    const bool previewMap = hasOption("--map-preview");
    const bool singlePlayer = hasOption("--single-player");
    std::size_t singlePlayerBots = 5;
    for (int i = 1; i < argc; ++i)
        if (std::string_view(argv[i]) == "--bots")
        {
            int count = -1;
            if (++i < argc)
                count = std::atoi(argv[i]);
            if (count < 0 || count > 15 || (i < argc && std::string_view(argv[i]) != std::to_string(count)))
            {
                std::cerr << "--bots requires a number from 0 through 15\n";
                return 1;
            }
            singlePlayerBots = static_cast<std::size_t>(count);
        }
    std::string mapPath;
    for (int i = 1; i < argc; ++i)
        if (std::string_view(argv[i]) == "--map")
        {
            if (++i >= argc)
            {
                std::cerr << "--map requires a map file path\n";
                return 1;
            }
            mapPath = argv[i];
        }
    std::string tlsPin;
    if (authenticationMode == nexilis::server::AuthenticationMode::tls)
    {
        tlsPin = tlsOptions.pin;
        if (tlsPin.empty())
        {
            const char* environmentPin = std::getenv("NX3D_TLS_PIN");
            if (environmentPin)
                tlsPin = environmentPin;
        }
        if (tlsPin.empty())
            tlsPin = nx3d::findServerPin(tlsOptions, argv[0]);
    }
    if (authenticationMode == nexilis::server::AuthenticationMode::tls &&
        !nx3d::isValidPublicKeyPin(tlsPin) && !previewMap && !editMap && !singlePlayer)
    {
        std::cerr << "A valid server public-key pin is required for TLS. "
                  << "Pass -tls-pin <64 hex digits> or provide tls/server.pin.\n";
        return 1;
    }

    nx3d::client::ClientApp app(serverAddress, username, argc > 1 && !previewMap && !editMap,
                                previewMap, editMap, mapPath, authenticationMode, tlsPin, singlePlayer,
                                singlePlayerBots);
    app.run();

    return 0;
}
