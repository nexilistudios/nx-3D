#include <client/app/smoke_visibility.hh>

#include <cstdlib>

int main()
{
    spear::rendering::SmokeEmitter smoke;
    smoke.position = {0.0f, 0.0f, 0.0f};
    smoke.radius = 165.0f;
    smoke.endSize = 159.0f;

    const glm::vec3 camera{-400.0f, 0.0f, 0.0f};
    const glm::vec3 head{400.0f, 0.0f, 0.0f};
    if (!nx3d::client::smokeBlocksNameplate(smoke, camera, head))
        return EXIT_FAILURE;
    if (nx3d::client::smokeBlocksNameplate(smoke, camera, {-300.0f, 0.0f, 0.0f}))
        return EXIT_FAILURE; // Smoke behind the player does not obscure their name.
    if (nx3d::client::smokeBlocksNameplate(smoke, camera, {400.0f, 700.0f, 0.0f}))
        return EXIT_FAILURE; // A sight line above the cloud remains clear.
    smoke.enabled = false;
    if (nx3d::client::smokeBlocksNameplate(smoke, camera, head))
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
