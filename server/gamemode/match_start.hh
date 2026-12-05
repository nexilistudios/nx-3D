#ifndef NX3D_SERVER_GAMEMODE_MATCH_START_HH
#define NX3D_SERVER_GAMEMODE_MATCH_START_HH

#include <server/room_event.hh>
#include <shared/match_start.hh>

#include <nexilis/server/client_storage.hh>
#include <nexilis/server/room.hh>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace nx3d::server::gamemode
{
class MatchStart
{
public:
    bool active() const
    {
        std::lock_guard lock(m_mutex);
        return m_remaining > 0.0f;
    }

    void start()
    {
        std::lock_guard lock(m_mutex);
        startLocked();
    }

    bool startFirst(const nexilis::server::Room& room)
    {
        std::lock_guard lock(m_mutex);
        if (m_started || room.getClients().empty())
            return false;
        startLocked();
        return true;
    }

    void publish(nexilis::server::Room& room) const
    {
        std::lock_guard lock(m_mutex);
        room.broadcastToAll(event(room));
    }

    void sendTo(const nexilis::server::Room& room, uint64_t id) const
    {
        std::lock_guard lock(m_mutex);
        if (m_remaining <= 0.0f)
            return;
        auto user = nexilis::server::ClientStorage::getClientById(id);
        if (user && user->isBoostTCPSet())
            user->boostTCPSend(event(room));
    }

    // Returns whether this tick began with the countdown running.
    bool advance(nexilis::server::Room& room, float dt)
    {
        std::lock_guard lock(m_mutex);
        if (room.getClients().empty())
        {
            m_remaining = 0.0f;
            m_started = false;
            return false;
        }
        if (m_remaining <= 0.0f)
            return false;
        m_remaining = std::max(0.0f, m_remaining - dt);
        if (m_remaining == 0.0f)
            room.broadcastToAll(event(room));
        return true;
    }

private:
    void startLocked()
    {
        m_started = true;
        m_remaining = nx3d::match_start::kSeconds;
    }

    nexilis::nx_data event(const nexilis::server::Room& room) const
    {
        const auto milliseconds = static_cast<int>(std::ceil(m_remaining * 1000.0f));
        return roomEvent(room.getId(), nx3d::match_start::kEvent, std::to_string(milliseconds));
    }

    mutable std::mutex m_mutex;
    bool m_started = false;
    float m_remaining = 0.0f;
};
} // namespace nx3d::server::gamemode

#endif
