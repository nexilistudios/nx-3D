#ifndef NX3D_CLIENT_APP_COSMETIC_PHYSICS_HH
#define NX3D_CLIENT_APP_COSMETIC_PHYSICS_HH

#include <btBulletDynamicsCommon.h>

namespace nx3d::client
{

inline void addCosmeticRigidBody(btDiscreteDynamicsWorld& world, btRigidBody& body)
{
    // Prediction must agree with the server, which collides players against
    // the map only. Keep cosmetic bodies out of the default ray, sweep and
    // contact queries while still letting them land on static map geometry.
    world.removeRigidBody(&body);
    world.addRigidBody(&body, btBroadphaseProxy::DebrisFilter,
                       btBroadphaseProxy::StaticFilter);
}

} // namespace nx3d::client

#endif
