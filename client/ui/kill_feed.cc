#include <client/ui/kill_feed.hh>

#include <client/chat/chat_text.hh>
#include <client/project_root.hh>
#include <shared/nx_objects.hh>

#include <spear/rendering/vulkan/texture/stb_texture.hh>
#include <SDL3_image/SDL_image.h>

#include <algorithm>
#include <array>
#include <vector>

namespace nx3d::client::ui
{
namespace
{
constexpr std::size_t kMaxEntries = 5;
constexpr auto kEntryLifetime = std::chrono::seconds(4);
constexpr int kRowHeight = 28;
constexpr int kRowGap = 3;
constexpr int kPadding = 9;
constexpr int kPartGap = 7;

struct Part
{
    std::shared_ptr<SDL_Surface> image;
    int divisor = 1;
};

struct Row
{
    std::array<Part, 4> parts;
    int width = 2 * kPadding;
    bool involvesLocalPlayer = false;
};

std::string displayName(std::string_view name, uint64_t id)
{
    constexpr std::size_t kNameLimit = 18;
    auto text = chat::truncate(name, kNameLimit);
    for (char& character : text)
    {
        const auto byte = static_cast<unsigned char>(character);
        if (byte < 0x20u || byte == 0x7fu)
            character = ' ';
    }
    if (text.find_first_not_of(' ') == std::string::npos)
        return "Player " + std::to_string(id);
    if (chat::characterCount(name) > kNameLimit)
        text = chat::truncate(text, kNameLimit - 1) + "…";
    return text;
}
} // namespace

KillFeed::KillFeed(VkDevice device, VkPhysicalDevice physicalDevice, VkCommandPool commandPool,
                   VkQueue graphicsQueue, VkDescriptorPool descriptorPool,
                   VkDescriptorSetLayout descriptorSetLayout, const std::string& fontPath)
    : m_device(device), m_physicalDevice(physicalDevice), m_commandPool(commandPool),
      m_graphicsQueue(graphicsQueue), m_descriptorPool(descriptorPool),
      m_descriptorSetLayout(descriptorSetLayout),
      m_font(TTF_OpenFont(fontPath.c_str(), 16.0f), TTF_CloseFont)
{
}

void KillFeed::add(kill_feed::Entry entry, uint64_t localPlayerId)
{
    m_entries.push_front({std::move(entry), Clock::now() + kEntryLifetime, localPlayerId});
    if (m_entries.size() > kMaxEntries)
        m_entries.pop_back();
    m_dirty = true;
}

void KillFeed::clear()
{
    m_entries.clear();
}

std::shared_ptr<SDL_Surface> KillFeed::icon(const std::string& name)
{
    if (!nx3d::findNXObject(name) && name != "headshot" && name != "fall")
        return {};
    if (auto found = m_icons.find(name); found != m_icons.end())
        return found->second;
    auto path = nx3d::projectAssetPath("kill_feed/" + name + ".png");
    return m_icons.emplace(name, std::shared_ptr<SDL_Surface>(IMG_Load(path.c_str()), SDL_DestroySurface))
            .first->second;
}

void KillFeed::prepare(int width, int height)
{
    const auto now = Clock::now();
    while (!m_entries.empty() && m_entries.back().expires <= now)
    {
        m_entries.pop_back();
        m_dirty = true;
    }
    if (m_entries.empty() || !m_font || width <= 0 || height <= 0 ||
        (!m_dirty && width == m_width && height == m_height))
        return;

    auto text = [&](const std::string& name, SDL_Color color)
    {
        return std::shared_ptr<SDL_Surface>(
                TTF_RenderText_Blended(m_font.get(), name.c_str(), name.size(), color), SDL_DestroySurface);
    };

    std::vector<Row> rows;
    int panelWidth = 0;
    for (const auto& entry : m_entries)
    {
        const auto& event = entry.event;
        const bool localKiller = event.killerId != 0 && event.killerId == entry.localPlayerId;
        const bool localVictim = event.victimId == entry.localPlayerId;
        constexpr SDL_Color white{240, 244, 249, 255};
        Row row;
        row.involvesLocalPlayer = localKiller || localVictim;
        if (event.killerId != 0 && event.killerId != event.victimId)
            row.parts[0].image = text(displayName(event.killer, event.killerId),
                                      localKiller ? SDL_Color{137, 219, 255, 255} : white);
        if (auto weapon = icon(event.weapon))
            row.parts[1] = {std::move(weapon), 2};
        else
            row.parts[1].image = text(chat::truncate(event.weapon, 18), white);
        if (event.headshot)
            row.parts[2] = {icon("headshot"), 2};
        row.parts[3].image = text(displayName(event.victim, event.victimId),
                                  localVictim ? SDL_Color{255, 155, 151, 255} : white);

        int partCount = 0;
        for (const auto& part : row.parts)
            if (part.image)
            {
                row.width += part.image->w / part.divisor;
                ++partCount;
            }
        row.width += std::max(0, partCount - 1) * kPartGap;
        panelWidth = std::max(panelWidth, row.width);
        rows.push_back(std::move(row));
    }

    const int panelHeight = static_cast<int>(rows.size()) * (kRowHeight + kRowGap) - kRowGap;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> panel(
            SDL_CreateSurface(panelWidth, panelHeight, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!panel)
        return;
    SDL_FillSurfaceRect(panel.get(), nullptr, SDL_MapSurfaceRGBA(panel.get(), 0, 0, 0, 0));
    int y = 0;
    for (const auto& row : rows)
    {
        const SDL_Rect background{panelWidth - row.width, y, row.width, kRowHeight};
        const auto color = row.involvesLocalPlayer ? SDL_MapSurfaceRGBA(panel.get(), 21, 40, 56, 235)
                                                   : SDL_MapSurfaceRGBA(panel.get(), 13, 19, 26, 218);
        SDL_FillSurfaceRect(panel.get(), &background, color);
        int x = background.x + kPadding;
        for (const auto& part : row.parts)
        {
            if (!part.image)
                continue;
            const int partHeight = part.image->h / part.divisor;
            SDL_Rect target{x, y + (kRowHeight - partHeight) / 2,
                            part.image->w / part.divisor, partHeight};
            SDL_BlitSurfaceScaled(part.image.get(), nullptr, panel.get(), &target, SDL_SCALEMODE_LINEAR);
            x += target.w + kPartGap;
        }
        y += kRowHeight + kRowGap;
    }

    auto texture = std::make_shared<spear::rendering::vulkan::STBTexture>(
            m_device, m_physicalDevice, m_commandPool, m_graphicsQueue);
    texture->loadFromRGBA(static_cast<const unsigned char*>(panel->pixels), panelWidth, panelHeight);
    auto quad = std::make_unique<spear::ui::vulkan::Quad2D>(
            m_device, m_physicalDevice, m_descriptorPool, m_descriptorSetLayout, texture);
    const float scale = std::min(std::clamp(height / 900.0f, 0.85f, 2.5f), width / (panelWidth + 32.0f));
    const glm::vec2 unit{2.0f * scale / width, 2.0f * scale / height};
    const glm::vec2 size = unit * glm::vec2(panelWidth, panelHeight);
    quad->setPosition(glm::vec2(1.0f) - size - 14.0f * unit);
    quad->setSize(size);
    m_panel = std::move(quad);
    m_width = width;
    m_height = height;
    m_dirty = false;
}

void KillFeed::render(spear::ui::RenderContext context)
{
    if (!m_entries.empty() && m_panel)
        m_panel->render(context);
}
} // namespace nx3d::client::ui
