#include "replica.h"

#include <sstream>

namespace splix
{
namespace
{
bool valid_id(int id)
{
    return id >= 1 && id <= kMaxPlayers;
}
} // namespace

void Replica::load_names(const std::string &text)
{
    std::istringstream in(text);
    std::string name;
    int id;
    while (in >> name >> id)
        names_[id] = name;
}

bool Replica::load_self(const std::string &text)
{
    std::istringstream in(text);
    std::string name;
    int id, y, x;
    if (!(in >> name >> id >> y >> x) || !valid_id(id) || !Board::playable(y, x))
        return false;
    self_ = id;
    players_[id] = {name, y, x};
    return true;
}

bool Replica::load_board(const std::string &text)
{
    std::istringstream in(text);
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
        {
            int cell;
            if (!(in >> cell) || cell < -kMaxPlayers || cell > kMaxPlayers)
                return false;
            board_.set(y, x, cell);
        }
    // The snapshot is taken before this player's territory is placed.
    const RemotePlayer &me = players_.at(self_);
    board_.claim_start(self_, me.y, me.x);
    return true;
}

bool Replica::apply(const std::string &message)
{
    std::istringstream in(message);
    std::string name;
    int id, y, x;
    if (!(in >> name >> id >> y >> x) || !valid_id(id) || id == self_)
        return true;

    if (players_.count(id))
        return step(id, y, x);
    if (!Board::playable(y, x))
    {
        remove(id); // left before this client saw them move
        return true;
    }
    bool was_here = names_.erase(id) > 0;
    players_[id] = {name, y, x};
    if (was_here)
        return step(id, y, x); // their territory came with the snapshot
    board_.claim_start(id, y, x);
    return true;
}

bool Replica::move_self(int y, int x)
{
    return step(self_, y, x);
}

bool Replica::step(int id, int y, int x)
{
    Outcome outcome = board_.move(id, y, x);
    if (outcome.result == MoveResult::Died)
    {
        remove(id);
        return id != self_;
    }
    players_[id].y = y;
    players_[id].x = x;
    if (outcome.result == MoveResult::Killed)
    {
        remove(outcome.victim);
        return outcome.victim != self_;
    }
    return true;
}

void Replica::remove(int id)
{
    board_.remove(id);
    players_.erase(id);
    names_.erase(id);
}

std::map<int, int> Replica::scores() const
{
    std::map<int, int> result;
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            if (board_.at(y, x) < 0)
                ++result[-board_.at(y, x)];
    return result;
}

void Replica::render(int (&out)[kMapHeight][kMapWidth]) const
{
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            out[y][x] = board_.at(y, x);
    for (const auto &[id, player] : players_)
        out[player.y][player.x] = id + kHeadOffset;
}
} // namespace splix
