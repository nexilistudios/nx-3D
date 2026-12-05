#ifndef NX3D_CLIENT_UI_LEADERBOARD_ENTRY_HH
#define NX3D_CLIENT_UI_LEADERBOARD_ENTRY_HH

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>

namespace nx3d::client::ui
{

/// One row of the in-game leaderboard.
struct LeaderboardEntry
{
    uint64_t id = 0;
    std::string username;
    std::string team;
    uint64_t kills = 0;
    uint64_t deaths = 0;
};

inline void mergeLeaderboardEntry(std::unordered_map<uint64_t, LeaderboardEntry>& players,
                                  LeaderboardEntry entry)
{
    if (entry.id == 0)
        return;

    // Join snapshots can be published after a concurrent team assignment.
    // A player's team stays assigned for the rest of their room membership,
    // so an empty team cannot supersede a known team (or its newer stats).
    const auto known = players.find(entry.id);
    if (entry.team.empty() && known != players.end() && !known->second.team.empty())
        return;

    players.insert_or_assign(entry.id, std::move(entry));
}

} // namespace nx3d::client::ui

#endif
