#ifndef NX3D_CLIENT_APP_KEY_BINDINGS_HH
#define NX3D_CLIENT_APP_KEY_BINDINGS_HH

#include <SDL3/SDL.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <ostream>
#include <string>

namespace nx3d::client
{
enum class KeyAction : std::size_t
{
    secondaryFire,
    count
};

inline constexpr SDL_Keycode kNoKey = SDLK_UNKNOWN;
inline constexpr SDL_Keycode kDefaultSecondaryFireKey = SDLK_K;
inline constexpr const char* kKeyBindingsVersion = "keybinds_v1";

struct KeyBindings
{
    std::array<SDL_Keycode, static_cast<std::size_t>(KeyAction::count)> keys{};

    SDL_Keycode& operator[](KeyAction action)
    {
        return keys[static_cast<std::size_t>(action)];
    }
    SDL_Keycode operator[](KeyAction action) const
    {
        return keys[static_cast<std::size_t>(action)];
    }
    bool isBound(KeyAction action) const
    {
        return (*this)[action] != kNoKey;
    }
    bool matches(KeyAction action, SDL_Keycode key) const
    {
        return key != kNoKey && (*this)[action] == key;
    }
    bool isBoundTo(SDL_Keycode key) const
    {
        if (key == kNoKey) return false;
        for (SDL_Keycode bound : keys)
            if (bound == key) return true;
        return false;
    }
    bool operator==(const KeyBindings&) const = default;
};

inline bool isReservedKey(SDL_Keycode key)
{
    switch (key)
    {
    case SDLK_ESCAPE:
    case SDLK_RETURN: case SDLK_KP_ENTER:
    case SDLK_BACKSPACE: case SDLK_DELETE:
    case SDLK_TAB:
    case SDLK_SPACE:
    case SDLK_LCTRL: case SDLK_RCTRL:
    case SDLK_LSHIFT: case SDLK_RSHIFT:
    case SDLK_LALT: case SDLK_RALT:
    case SDLK_LGUI: case SDLK_RGUI:
    case SDLK_UP: case SDLK_DOWN: case SDLK_LEFT: case SDLK_RIGHT:
    case SDLK_W: case SDLK_A: case SDLK_S: case SDLK_D:
    case SDLK_R: case SDLK_G: case SDLK_F: case SDLK_E: case SDLK_B: case SDLK_Y:
    case SDLK_1: case SDLK_2: case SDLK_3: case SDLK_4: case SDLK_5:
        return true;
    default:
        return false;
    }
}

inline bool isValidKey(SDL_Keycode key)
{
    if (key == kNoKey || isReservedKey(key)) return false;
    const char* name = SDL_GetKeyName(key);
    return name && name[0] != '\0' && SDL_GetKeyFromName(name) == key;
}

inline SDL_Keycode sanitizeKey(SDL_Keycode key)
{
    return isValidKey(key) ? key : kNoKey;
}

inline bool setKeyBinding(KeyBindings& bindings, KeyAction action, SDL_Keycode key)
{
    if (key != kNoKey && !isValidKey(key)) return false;
    bindings[action] = key;
    return true;
}

inline std::string keyBindingLabel(SDL_Keycode key)
{
    if (!isValidKey(key)) return "Off";
    return std::string("On (") + SDL_GetKeyName(key) + ")";
}

inline bool readKeyBindings(std::istream& file, KeyBindings& bindings)
{
    std::string version;
    if (!(file >> version) || version != kKeyBindingsVersion) return false;
    KeyBindings parsed;
    std::size_t read = 0;
    for (auto& key : parsed.keys)
    {
        unsigned int code = 0;
        if (!(file >> code)) break;
        key = sanitizeKey(static_cast<SDL_Keycode>(code));
        ++read;
    }
    if (read == 0) return false;
    bindings = parsed;
    return true;
}

inline void writeKeyBindings(std::ostream& file, const KeyBindings& bindings)
{
    file << kKeyBindingsVersion;
    for (SDL_Keycode key : bindings.keys)
        file << ' ' << static_cast<std::uint32_t>(key);
    file << '\n';
}
}
#endif
