#include <client/gun/weapon_motion.hh>
#include <shared/player_rules.hh>

#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace

int main()
{
    using nx3d::client::gun::WeaponMotion;
    try
    {
        for (int fps : {30, 60, 144})
        {
            WeaponMotion motion;
            motion.kick(0.1f);
            for (int frame = 0; frame < fps; ++frame)
                motion.update(1.0f / fps, {0.0f, 10.0f, 0.0f}, true);
            require(glm::length(motion.bob) == 0.0f, "Vertical jitter caused weapon bob");
            require(std::abs(motion.recoil - 0.1f * std::exp(-10.0f)) < 0.000001f,
                    "Recoil recovery depends on frame rate");

            for (int frame = 0; frame < fps * 2; ++frame)
            {
                motion.update(1.0f / fps, {nx3d::kWalkSpeed, 0.0f, 0.0f}, true);
                require(std::abs(motion.bob.x) <= 0.0041f && std::abs(motion.bob.y) <= 0.0031f,
                        "Walking motion exceeds its bounds");
            }
            require(std::abs(motion.phase) < 0.0001f || std::abs(motion.phase - 6.2831853f) < 0.0001f,
                    "Walking cadence is not three cycles in two seconds");
            for (int frame = 0; frame < fps; ++frame)
                motion.update(1.0f / fps, {0.2f, 0.0f, 0.1f}, true);
            require(glm::length(motion.bob) < 0.000001f, "Weapon fails to settle at rest");

            motion.startReload(2.0f);
            require(motion.magazineOffset() == 0.0f,
                    "Magazine starts detached");
            for (int frame = 0; frame < fps; ++frame)
                motion.update(1.0f / fps, {}, true);
            require(motion.reload_offset.y < -0.11f && motion.reload_tilt < -23.0f &&
                            motion.reload_pitch > 9.0f,
                    "Reload pose does not lower and tilt the gun");
            require(motion.magazineOffset() > 0.99f,
                    "Reload does not pull the magazine out");
            for (int frame = 0; frame < fps; ++frame)
                motion.update(1.0f / fps, {}, true);
            require(motion.reload_duration == 0.0f &&
                            glm::length(motion.reload_offset) == 0.0f &&
                            motion.reload_tilt == 0.0f && motion.magazineOffset() == 0.0f,
                    "Reload animation does not settle when reloading finishes");
        }
        {
            // A shot cycles the action once and pushes the gun back.
            WeaponMotion motion;
            motion.action = nx3d::client::gun::weaponAction("ak47");
            motion.fire(0.1f);
            require(motion.kickback > 0.0f && motion.recoil > 0.0f, "Shot does not kick the gun");
            motion.update(motion.action.cycleSeconds * 0.3f, {}, true);
            require(std::abs(motion.boltOffset() - motion.action.boltTravel) < 0.001f,
                    "Bolt does not reach full travel during the cycle");
            motion.update(1.0f, {}, true);
            require(motion.boltOffset() == 0.0f && motion.cycle_elapsed < 0.0f &&
                            motion.kickback < 0.001f,
                    "Shot cycle does not return the bolt");

            // A pump waits before it is worked.
            motion.action = nx3d::client::gun::weaponAction("shotgun");
            motion.fire(0.1f);
            motion.update(motion.action.cycleDelay * 0.5f, {}, true);
            require(motion.boltOffset() == 0.0f, "Pump moves before its delay");
            motion.update(motion.action.cycleDelay * 0.5f + motion.action.cycleSeconds * 0.3f,
                          {}, true);
            require(motion.boltOffset() > motion.action.boltTravel * 0.95f,
                    "Pump is not worked after a shot");

            // Reload racks the bolt only after the magazine has seated.
            motion = {};
            motion.startReload(1.0f);
            bool rackedEarly = false;
            float rack = 0.0f;
            for (int frame = 0; frame < 100; ++frame)
            {
                motion.update(0.01f, {}, true);
                const float progress = (frame + 1) * 0.01f;
                if (progress < 0.84f && motion.boltOffset() > 0.0f)
                    rackedEarly = true;
                rack = std::max(rack, motion.boltOffset());
            }
            require(!rackedEarly && rack > motion.action.boltTravel * 0.9f,
                    "Reload does not rack the bolt after seating the magazine");
        }

        WeaponMotion motion;
        motion.update(1.0f / 60.0f, {nx3d::kWalkSpeed, 0.0f, 0.0f}, false);
        motion.update(1.0f / 60.0f, {100000.0f, 0.0f, 0.0f}, true);
        require(glm::length(motion.bob) == 0.0f, "Airborne motion or teleport causes bob");
        motion.update(std::numeric_limits<float>::quiet_NaN(), {}, true);
        motion.kick(std::numeric_limits<float>::infinity());
        motion.startReload(std::numeric_limits<float>::quiet_NaN());
        require(std::isfinite(motion.recoil) && std::isfinite(motion.phase), "Invalid input poisons animation");
        require(motion.reload_duration == 0.0f, "Invalid reload duration starts animation");
        std::cout << "Weapon motion checks passed at 30, 60 and 144 FPS\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
