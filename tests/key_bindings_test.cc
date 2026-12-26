#include <client/app/key_bindings.hh>

#include <SDL3/SDL.h>

#include <sstream>
#include <stdexcept>
#include <string>

using namespace nx3d::client;

int main()
{
    auto check = [](bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    };
    check(SDL_Init(SDL_INIT_EVENTS), "Could not initialize SDL events");

    KeyBindings bindings;
    check(!bindings.isBound(KeyAction::secondaryFire), "Secondary fire should start unbound");
    check(kDefaultSecondaryFireKey == SDLK_K, "Default secondary fire key should be K");
    check(keyBindingLabel(kNoKey) == "Off", "Unbound label should be Off");
    check(keyBindingLabel(SDLK_K) == "On (K)", "Bound label should show the key name");

    check(setKeyBinding(bindings, KeyAction::secondaryFire, kDefaultSecondaryFireKey),
          "Default K binding should be accepted");
    check(bindings.matches(KeyAction::secondaryFire, SDLK_K), "K should fire when bound");
    check(bindings.isBoundTo(SDLK_K), "Bound key should be reported");
    check(!bindings.matches(KeyAction::secondaryFire, SDLK_L), "Other keys should not fire");

    check(!setKeyBinding(bindings, KeyAction::secondaryFire, SDLK_W), "Movement keys should be reserved");
    check(!setKeyBinding(bindings, KeyAction::secondaryFire, SDLK_ESCAPE), "Escape should be reserved");
    check(!setKeyBinding(bindings, KeyAction::secondaryFire, SDLK_TAB), "Tab should be reserved");
    check(!setKeyBinding(bindings, KeyAction::secondaryFire, static_cast<SDL_Keycode>(0x4000ffffu)),
          "Unknown keycodes should be rejected");
    check(bindings.matches(KeyAction::secondaryFire, SDLK_K), "Rejected remaps should keep the old binding");

    check(setKeyBinding(bindings, KeyAction::secondaryFire, SDLK_L), "Remapping to another key should succeed");
    check(bindings.matches(KeyAction::secondaryFire, SDLK_L), "Remapped key should fire");
    check(!bindings.matches(KeyAction::secondaryFire, SDLK_K), "Previous key should stop firing");
    check(keyBindingLabel(SDLK_L) == "On (L)", "Remapped label should show the new key");

    check(setKeyBinding(bindings, KeyAction::secondaryFire, kNoKey), "Unbinding should succeed");
    check(!bindings.isBound(KeyAction::secondaryFire), "Unbound key should disable secondary fire");
    check(setKeyBinding(bindings, KeyAction::secondaryFire, SDLK_P), "P should be bindable");

    std::stringstream stored;
    writeKeyBindings(stored, bindings);
    KeyBindings loaded;
    check(readKeyBindings(stored, loaded), "Stored keybindings should be readable");
    check(loaded == bindings, "Keybindings should survive serialization");

    std::stringstream missing;
    check(!readKeyBindings(missing, loaded), "Old settings should fail to read keybindings");
    check(loaded == bindings, "Unreadable keybindings should not change loaded settings");

    std::stringstream corrupt("keybinds_v1 99999999\n");
    check(readKeyBindings(corrupt, loaded), "Corrupt keybindings line should parse");
    check(!loaded.isBound(KeyAction::secondaryFire), "Invalid stored key should be unbound");

    std::stringstream reserved("keybinds_v1 " + std::to_string(static_cast<unsigned int>(SDLK_W)) + "\n");
    check(readKeyBindings(reserved, loaded), "Reserved keybindings line should parse");
    check(!loaded.isBound(KeyAction::secondaryFire), "Reserved stored key should be unbound");

    std::stringstream wrongVersion("keybinds_v2 107\n");
    check(!readKeyBindings(wrongVersion, loaded), "Unknown keybindings version should be rejected");
    check(!loaded.isBound(KeyAction::secondaryFire), "Rejected keybindings should not change loaded settings");

    SDL_Quit();
}
