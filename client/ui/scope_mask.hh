#ifndef NX3D_CLIENT_UI_SCOPE_MASK_HH
#define NX3D_CLIENT_UI_SCOPE_MASK_HH

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace nx3d::client::ui
{

// RGBA overlay in physical pixels: transparent sight picture, circular black
// housing, and a fixed cross reticle independent of crosshair settings.
inline std::vector<uint8_t> scopeMask(int width, int height)
{
    if (width <= 0 || height <= 0)
        return {};
    std::vector<uint8_t> pixels(static_cast<std::size_t>(width) * height * 4, 0);
    const float radius = 0.43f * static_cast<float>(std::min(width, height));
    const float centerX = width * 0.5f;
    const float centerY = height * 0.5f;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const float dx = x + 0.5f - centerX;
            const float dy = y + 0.5f - centerY;
            const float distance = std::hypot(dx, dy);
            const auto offset = (static_cast<std::size_t>(y) * width + x) * 4;
            if (distance >= radius - 2.0f)
                pixels[offset + 3] = static_cast<uint8_t>(
                        std::clamp((distance - radius + 2.0f) * 255.0f, 0.0f, 255.0f));
            else if (std::abs(dx) <= 1.0f || std::abs(dy) <= 1.0f)
                pixels[offset + 3] = 230;
            else if (std::abs(dx) <= 2.5f || std::abs(dy) <= 2.5f)
            {
                pixels[offset] = pixels[offset + 1] = pixels[offset + 2] = 225;
                pixels[offset + 3] = 170;
            }
        }
    return pixels;
}

} // namespace nx3d::client::ui

#endif
