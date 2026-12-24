// Rules of the game, with no networking, so they can be tested on their own.
#ifndef SPLIX_GAME_H
#define SPLIX_GAME_H

#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace splix
{
constexpr int kMapHeight = 100;
constexpr int kMapWidth = 100;
// Players may not enter the last two rows and columns (the client draws its border there).
constexpr int kPlayHeight = kMapHeight - 2;
constexpr int kPlayWidth = kMapWidth - 2;
// The client keeps players in a 10-entry table indexed by id - 1.
constexpr int kMaxPlayers = 10;

enum class MoveResult
{
    Moved,
    Died,   // left the map or ran into their own trail
    Killed, // crossed another player's trail; see Outcome::victim
};

struct Outcome
{
    MoveResult result;
    int victim = 0;
};

// Cells hold 0 (empty), id (that player's trail) or -id (that player's territory).
class Board
{
public:
    static bool playable(int y, int x);
    int at(int y, int x) const { return cells_[y][x]; }
    void set(int y, int x, int value);

    // Applies one step. The caller removes players who died, including the victim.
    Outcome move(int id, int y, int x);
    // Turns a player's trail, and everything it encloses, into territory.
    // Costs a flood fill of the whole board, unless nothing the result depends on has changed.
    void capture(int id);
    void claim_start(int id, int y, int x);
    void remove(int id);
    // Prefers a spot where the 5x5 starting territory covers nobody. Empty when the board is full.
    std::optional<std::pair<int, int>> find_spawn(std::mt19937 &rng) const;
    std::string serialize() const;

private:
    int cells_[kMapHeight][kMapWidth] = {};
    // By player id: none of the player's cells changed since the last capture(), so another would do nothing.
    bool settled_[kMaxPlayers + 1] = {};
};

// Parses "id y x". Rejects anything else, including trailing text and overflow.
struct Position
{
    int id, y, x;
};
std::optional<int> parse_int(const std::string &text);
std::optional<Position> parse_position(const std::string &text);
// First word of the name, at most 19 bytes: names are separated by spaces on the wire.
std::string clean_name(const std::string &raw);
} // namespace splix

#endif
