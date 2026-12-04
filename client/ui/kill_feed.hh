#ifndef NX3D_CLIENT_UI_KILL_FEED_HH
#define NX3D_CLIENT_UI_KILL_FEED_HH

#include <shared/kill_feed.hh>

#include <spear/rendering/vulkan/ui/quad_2d.hh>
#include <SDL3_ttf/SDL_ttf.h>

#include <chrono>
#include <deque>
#include <memory>
#include <unordered_map>

namespace nx3d::client::ui
{
class KillFeed
{
public:
    KillFeed(VkDevice device, VkPhysicalDevice physicalDevice, VkCommandPool commandPool,
             VkQueue graphicsQueue, VkDescriptorPool descriptorPool,
             VkDescriptorSetLayout descriptorSetLayout, const std::string& fontPath);

    void add(kill_feed::Entry entry, uint64_t localPlayerId);
    void clear();
    void prepare(int width, int height);
    void render(spear::ui::RenderContext context);

private:
    using Clock = std::chrono::steady_clock;

    struct TimedEntry
    {
        kill_feed::Entry event;
        Clock::time_point expires;
        uint64_t localPlayerId;
    };

    std::shared_ptr<SDL_Surface> icon(const std::string& name);

    VkDevice m_device;
    VkPhysicalDevice m_physicalDevice;
    VkCommandPool m_commandPool;
    VkQueue m_graphicsQueue;
    VkDescriptorPool m_descriptorPool;
    VkDescriptorSetLayout m_descriptorSetLayout;
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> m_font;
    std::deque<TimedEntry> m_entries;
    std::unordered_map<std::string, std::shared_ptr<SDL_Surface>> m_icons;
    std::unique_ptr<spear::ui::vulkan::Quad2D> m_panel;
    bool m_dirty = false;
    int m_width = 0;
    int m_height = 0;
};
} // namespace nx3d::client::ui

#endif
