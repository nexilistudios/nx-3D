#include <client/ui/scope_mask.hh>

#include <stdexcept>
#include <utility>

int main()
{
    using nx3d::client::ui::scopeMask;
    if (!scopeMask(0, 600).empty())
        throw std::runtime_error("Invalid viewport produced a scope mask");
    for (const auto [width, height] : {std::pair{800, 600}, std::pair{600, 800}})
    {
        const auto mask = scopeMask(width, height);
        auto alpha = [&](int x, int y)
        { return mask[(static_cast<std::size_t>(y) * width + x) * 4 + 3]; };
        const int cx = width / 2, cy = height / 2;
        if (mask.size() != static_cast<std::size_t>(width) * height * 4 ||
            alpha(0, 0) != 255 || alpha(cx, cy) < 200 ||
            alpha(cx + 100, cy) < 200 || alpha(cx, cy + 100) < 200 ||
            alpha(cx + 100, cy + 100) != 0 ||
            alpha(cx + 240, cy + 240) != 255)
            throw std::runtime_error("Scope circle or cross reticle is incorrect");
    }
}
