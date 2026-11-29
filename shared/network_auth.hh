#ifndef NX3D_SHARED_NETWORK_AUTH_HH
#define NX3D_SHARED_NETWORK_AUTH_HH

#include <nexilis/server/authentication_mode.hh>

#include <shared/network_ports.hh>

#include <stdexcept>
#include <string_view>

namespace nx3d
{

inline nexilis::server::AuthenticationMode parseAuthenticationMode(int argc, char* const argv[])
{
    auto mode = nexilis::server::AuthenticationMode::password_protected;
    for (int i = 1; i < argc; ++i)
    {
        if (!isOption(argv[i], "-auth-mode"))
            continue;
        if (++i >= argc)
            throw std::invalid_argument("-auth-mode requires password_protected, default, or tls");
        const std::string_view value(argv[i]);
        if (value == "password_protected")
            mode = nexilis::server::AuthenticationMode::password_protected;
        else if (value == "default")
            mode = nexilis::server::AuthenticationMode::default_mode;
        else if (value == "tls")
            mode = nexilis::server::AuthenticationMode::tls;
        else
            throw std::invalid_argument("-auth-mode must be password_protected, default, or tls");
    }
    return mode;
}

} // namespace nx3d

#endif
