// The client's copy of the game. It applies the server's messages with the same
// rules the server uses (game.h), so both sides agree on who owns what.
#ifndef SPLIX_REPLICA_H
#define SPLIX_REPLICA_H

#include <map>
#include <string>

#include "game.h"

namespace splix
{
constexpr int kHeadOffset = 10000; // render() marks a player's position as id + kHeadOffset

struct RemotePlayer
{
    std::string name;
    int y, x;
};

class Replica
{
public:
    // The three datagrams sent when joining, in order.
    void load_names(const std::string &text);         // "name id name id ..."
    bool load_self(const std::string &text);          // "name id y x"
    bool load_board(const std::string &text);         // 100 x 100 cells

    // "name id y x" from the server. Returns false if this player died.
    bool apply(const std::string &message);
    // This player's own step. Returns false if it was fatal.
    bool move_self(int y, int x);

    int self() const { return self_; }
    const std::map<int, RemotePlayer> &players() const { return players_; }
    const Board &board() const { return board_; }
    std::map<int, int> scores() const; // cells of territory by player id
    void render(int (&out)[kMapHeight][kMapWidth]) const;

private:
    Board board_;
    std::map<int, RemotePlayer> players_;
    std::map<int, std::string> names_; // of players whose position is not known yet
    int self_ = 0;

    bool step(int id, int y, int x);
    void remove(int id);
};
} // namespace splix

#endif
