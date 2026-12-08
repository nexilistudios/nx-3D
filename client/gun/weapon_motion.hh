#ifndef NX3D_CLIENT_GUN_WEAPON_MOTION_HH
#define NX3D_CLIENT_GUN_WEAPON_MOTION_HH

#include <shared/player_rules.hh>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace nx3d::client::gun
{

// The magazine exits, pauses briefly, then seats before the weapon settles.
inline float magazineTravel(float progress)
{
    if (progress < 0.18f)
        return std::clamp(progress / 0.18f, 0.0f, 1.0f);
    if (progress < 0.58f)
        return 1.0f;
    return std::clamp((0.84f - progress) / 0.26f, 0.0f, 1.0f);
}

/// How a gun's moving part (bolt, slide, pump, or breech latch) is worked.
/// Distances are in model units along the barrel; the part moves backwards.
struct WeaponAction
{
    float boltTravel = 0.18f;
    /// Seconds for one full back-and-forward cycle after a shot.
    float cycleSeconds = 0.06f;
    /// Pause before a manual action (pump or bolt) is worked.
    float cycleDelay = 0.0f;
};

inline WeaponAction weaponAction(std::string_view type)
{
    if (type == "shotgun")
        return {0.32f, 0.38f, 0.12f};
    if (type == "awp")
        return {0.30f, 0.55f, 0.25f};
    if (type == "launcher")
        return {0.10f, 0.30f, 0.15f};
    if (type == "glock" || type == "usp" || type == "deagle")
        return {0.22f, 0.09f, 0.0f};
    return {};
}

/// Bolt position through one cycle: snaps back, then returns more slowly.
inline float cycleTravel(float t)
{
    if (!(t > 0.0f && t < 1.0f))
        return 0.0f;
    return t < 0.3f ? t / 0.3f : (1.0f - t) / 0.7f;
}

/// Bolt position for a shot fired `elapsed` seconds ago.
inline float shotBoltTravel(const WeaponAction& action, float elapsed)
{
    return cycleTravel((elapsed - action.cycleDelay) / action.cycleSeconds);
}

/// The bolt is racked once the fresh magazine has seated.
inline float reloadBoltTravel(float progress)
{
    return cycleTravel((progress - 0.84f) / 0.12f);
}

/// How far into the reload pose the gun is: eases in, holds, eases out.
inline float reloadPose(float progress)
{
    const auto smooth = [](float edge0, float edge1, float x)
    {
        const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    return smooth(0.0f, 0.15f, progress) * (1.0f - smooth(0.9f, 1.0f, progress));
}

/// Upward jolt as the magazine is pushed home.
inline float seatJolt(float progress)
{
    if (progress < 0.78f || progress > 0.88f)
        return 0.0f;
    return std::sin((progress - 0.78f) / 0.1f * 3.14159265f);
}

/// Seconds since the last shot as a 1 → 0 kick that decays like recoil.
inline float shotKick(float elapsed)
{
    return elapsed >= 0.0f ? std::exp(-14.0f * elapsed) : 0.0f;
}

// Presentation state only: update once per simulation frame, never per draw.
struct WeaponMotion
{
    WeaponAction action;
    float phase = 0.0f;
    glm::vec3 bob{0.0f};
    float recoil = 0.0f;
    float reload_elapsed = 0.0f;
    float reload_duration = 0.0f;
    glm::vec3 reload_offset{0.0f};
    float reload_tilt = 0.0f;
    float reload_pitch = 0.0f;
    /// Gun pushed back towards the camera by the last shots.
    float kickback = 0.0f;
    /// Seconds since the last shot; negative when no cycle is running.
    float cycle_elapsed = -1.0f;

    float magazineOffset() const
    {
        return reload_duration > 0.0f
                       ? magazineTravel(reload_elapsed / reload_duration) : 0.0f;
    }

    /// Bolt displacement in model units.
    float boltOffset() const
    {
        float travel = cycle_elapsed >= 0.0f ? shotBoltTravel(action, cycle_elapsed) : 0.0f;
        if (reload_duration > 0.0f)
            travel = std::max(travel, reloadBoltTravel(reload_elapsed / reload_duration));
        return travel * action.boltTravel;
    }

    void update(float dt, const glm::vec3& velocity, bool grounded)
    {
        if (!std::isfinite(dt) || dt <= 0.0f)
            return;
        const float speed = glm::length(glm::vec2(velocity.x, velocity.z));
        glm::vec3 target(0.0f);
        // Ignore ground-contact noise, vertical motion and teleport velocities.
        if (grounded && std::isfinite(speed) && speed > 20.0f && speed < 500.0f)
        {
            constexpr float tau = 6.28318530718f;
            const float pace = std::min(speed / nx3d::kWalkSpeed, 1.0f);
            phase = std::fmod(phase + dt * tau * 1.5f * pace, tau);
            target.x = std::sin(phase) * 0.004f * pace;
            target.y = std::cos(phase * 2.0f) * 0.003f * pace;
        }
        bob += (target - bob) * (1.0f - std::exp(-12.0f * dt));
        recoil *= std::exp(-10.0f * dt);
        kickback *= std::exp(-14.0f * dt);
        if (cycle_elapsed >= 0.0f)
        {
            cycle_elapsed += dt;
            if (cycle_elapsed >= action.cycleDelay + action.cycleSeconds)
                cycle_elapsed = -1.0f;
        }

        if (reload_duration > 0.0f)
        {
            if (dt >= reload_duration - reload_elapsed - 0.00001f)
                reload_elapsed = reload_duration;
            else
                reload_elapsed += dt;
            const float progress = reload_elapsed / reload_duration;
            const float pose = reloadPose(progress);
            // Roll the magazine well towards the camera, then jolt as the new
            // magazine seats and the bolt is racked.
            reload_offset = {0.03f * pose, -0.12f * pose + 0.02f * seatJolt(progress),
                             0.04f * pose};
            reload_tilt = -24.0f * pose;
            reload_pitch = 10.0f * pose;
            if (reload_elapsed >= reload_duration)
            {
                reload_duration = 0.0f;
                reload_offset = {};
                reload_tilt = 0.0f;
                reload_pitch = 0.0f;
            }
        }
    }

    void kick(float amount)
    {
        if (std::isfinite(amount) && amount > 0.0f)
            recoil = std::min(recoil + amount, 0.18f);
    }

    /// A shot: muzzle climb, push back, and one cycle of the action.
    void fire(float amount)
    {
        if (!std::isfinite(amount) || amount <= 0.0f)
            return;
        kick(amount);
        kickback = std::min(kickback + amount * 0.8f, 0.14f);
        cycle_elapsed = 0.0f;
    }

    void startReload(float duration)
    {
        if (!std::isfinite(duration) || duration <= 0.0f)
            return;
        reload_elapsed = 0.0f;
        reload_duration = duration;
        reload_offset = {};
        reload_tilt = 0.0f;
        reload_pitch = 0.0f;
        cycle_elapsed = -1.0f;
    }
};

} // namespace nx3d::client::gun

#endif
