#ifndef NX3D_CLIENT_APP_SMOKE_VISIBILITY_HH
#define NX3D_CLIENT_APP_SMOKE_VISIBILITY_HH

#include <spear/rendering/smoke.hh>

#include <glm/geometric.hpp>

#include <algorithm>

namespace nx3d::client
{

inline bool smokeBlocksNameplate(const spear::rendering::SmokeEmitter& smoke,
                                 const glm::vec3& camera, const glm::vec3& head)
{
    if (!smoke.enabled || smoke.opacity <= 0.0f)
        return false;

    // The particles spawn across the emitter disc and grow into soft billboards.
    // Approximate their dense area so HUD text cannot show through the cloud.
    const float radius = smoke.radius + smoke.endSize * 0.5f;
    const glm::vec3 segment = head - camera;
    const float lengthSquared = glm::dot(segment, segment);
    const float t = lengthSquared > 0.0f
            ? std::clamp(glm::dot(smoke.position - camera, segment) / lengthSquared, 0.0f, 1.0f)
            : 0.0f;
    const glm::vec3 nearest = camera + segment * t;
    return glm::dot(nearest - smoke.position, nearest - smoke.position) <= radius * radius;
}

} // namespace nx3d::client

#endif
