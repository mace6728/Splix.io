// Tests for the game rules and the client's replica. No framework needed.
#include <cstdlib>
#include <iostream>
#include <set>
#include <vector>

#include "../game.h"
#include "../replica.h"

using namespace splix;

static int failures = 0;
#define CHECK(condition)                                                          \
    do                                                                            \
    {                                                                             \
        if (!(condition))                                                         \
        {                                                                         \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition "\n";     \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static int count(const Board &board, int value)
{
    int n = 0;
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            n += board.at(y, x) == value;
    return n;
}

static void test_start_territory()
{
    Board board;
    board.claim_start(3, 50, 50);
    CHECK(count(board, -3) == 25);
    CHECK(board.at(48, 48) == -3 && board.at(52, 52) == -3 && board.at(47, 50) == 0);
    Board corner;
    corner.claim_start(1, 0, 0); // clipped by the edge
    CHECK(count(corner, -1) == 9);
}

static void test_loop_captures_interior()
{
    Board board;
    board.claim_start(1, 50, 50); // rows and columns 48-52
    // Out through the right side, up, and back in from above.
    for (int x = 53; x <= 56; ++x)
        CHECK(board.move(1, 50, x).result == MoveResult::Moved);
    for (int y = 49; y >= 44; --y)
        board.move(1, y, 56);
    for (int x = 55; x >= 50; --x)
        board.move(1, 44, x);
    for (int y = 45; y <= 48; ++y)
        board.move(1, y, 50);
    CHECK(count(board, 1) == 0); // the trail became territory
    CHECK(board.at(46, 53) == -1);
    CHECK(board.at(43, 53) == 0 && board.at(46, 57) == 0 && board.at(46, 49) == 0);
}

static void test_capture_takes_enclosed_enemy_cells()
{
    Board board;
    board.set(50, 50, -2);
    board.set(50, 51, 2);
    for (int i = 48; i <= 53; ++i)
        for (int cell : {48, 53})
        {
            board.set(i, cell, 1);
            board.set(cell, i, 1);
        }
    board.capture(1);
    CHECK(count(board, -1) == 36);
    CHECK(count(board, 2) == 0 && count(board, -2) == 0);
}

static void test_capture_against_the_edge()
{
    // The edge of the map is not a wall: an area open to it is not enclosed.
    Board board;
    for (int y = 0; y <= 5; ++y)
        board.set(y, 5, 1);
    for (int x = 0; x <= 5; ++x)
        board.set(5, x, 1);
    board.capture(1);
    CHECK(count(board, -1) == 11);
    // A closed loop that touches the edge does enclose its interior.
    for (int i = 0; i <= 5; ++i)
    {
        board.set(0, i, 1);
        board.set(i, 0, 1);
    }
    board.capture(1);
    CHECK(count(board, -1) == 36);
}

static void test_deaths()
{
    Board board;
    board.claim_start(1, 50, 50);
    board.move(1, 50, 53);
    board.move(1, 50, 54);
    CHECK(board.move(1, 50, 53).result == MoveResult::Died); // own trail
    for (auto [y, x] : {std::pair{-1, 5}, {5, -1}, {kPlayHeight, 5}, {5, kPlayWidth}, {99999, 99999}, {-2147483647 - 1, 2147483647}})
        CHECK(board.move(1, y, x).result == MoveResult::Died);
    CHECK(board.move(1, kPlayHeight - 1, kPlayWidth - 1).result == MoveResult::Moved);
}

static void test_kill()
{
    Board board;
    board.move(2, 30, 30);
    Outcome outcome = board.move(1, 30, 30);
    CHECK(outcome.result == MoveResult::Killed && outcome.victim == 2);
    CHECK(board.at(30, 30) == 1);
    board.set(31, 30, -2); // enemy territory is safe to enter
    CHECK(board.move(1, 31, 30).result == MoveResult::Moved);
}

static void test_remove()
{
    Board board;
    board.claim_start(1, 40, 40);
    board.claim_start(2, 60, 60);
    board.move(1, 40, 43);
    board.remove(1);
    CHECK(count(board, 1) == 0 && count(board, -1) == 0 && count(board, -2) == 25);
}

static void test_spawn()
{
    std::mt19937 rng(1);
    Board board;
    std::set<int> owners;
    for (int id = 1; id <= kMaxPlayers; ++id)
    {
        auto spot = board.find_spawn(rng);
        CHECK(spot.has_value());
        board.claim_start(id, spot->first, spot->second);
    }
    for (int id = 1; id <= kMaxPlayers; ++id)
        CHECK(count(board, -id) == 25); // nobody spawned on top of anyone
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            board.set(y, x, -1);
    CHECK(!board.find_spawn(rng));
    board.set(50, 50, 0);
    CHECK(board.find_spawn(rng) == std::pair(50, 50));
}

static void test_parsing()
{
    CHECK(parse_int("42") == 42 && parse_int("-7") == -7);
    for (const char *bad : {"", " ", "abc", "1x", " 1", "1 ", "+1", "99999999999", "0x10", "1.5"})
        CHECK(!parse_int(bad));
    auto position = parse_position("3 -1 20");
    CHECK(position && position->id == 3 && position->y == -1 && position->x == 20);
    CHECK(parse_position("  3   4 5\n"));
    for (const char *bad : {"", "1", "1 2", "1 2 3 4", "a b c", "1 2 3x", "1 2 99999999999"})
        CHECK(!parse_position(bad));
    CHECK(!parse_position(std::string("1 2 3\0", 6)));
    CHECK(clean_name("alice") == "alice" && clean_name("two words") == "two");
    CHECK(clean_name("") == "player" && clean_name("\x1b\x01") == "player");
    CHECK(clean_name(std::string(500, 'a')).size() == 19);
}

static bool same(const Board &a, const Board &b)
{
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            if (a.at(y, x) != b.at(y, x))
                return false;
    return true;
}

// The rules written as plainly as possible, to check Board's shortcuts against.
struct PlainBoard
{
    std::vector<std::vector<int>> cells{kMapHeight, std::vector<int>(kMapWidth)};

    void move(int id, int y, int x)
    {
        if (!Board::playable(y, x) || cells[y][x] == id)
            return;
        if (cells[y][x] != -id)
        {
            cells[y][x] = id;
            return;
        }
        // Spread "open to the edge" until nothing changes.
        std::vector<std::vector<bool>> open(kMapHeight, std::vector<bool>(kMapWidth));
        for (bool changed = true; changed;)
        {
            changed = false;
            auto visit = [&](int r, int c) {
                if (open[r][c] || std::abs(cells[r][c]) == id)
                    return;
                bool edge = r == 0 || c == 0 || r == kMapHeight - 1 || c == kMapWidth - 1;
                if (edge || open[r - 1][c] || open[r + 1][c] || open[r][c - 1] || open[r][c + 1])
                    open[r][c] = changed = true;
            };
            for (int r = 0; r < kMapHeight; ++r)
                for (int c = 0; c < kMapWidth; ++c)
                    visit(r, c);
            for (int r = kMapHeight - 1; r >= 0; --r)
                for (int c = kMapWidth - 1; c >= 0; --c)
                    visit(r, c);
        }
        for (int r = 0; r < kMapHeight; ++r)
            for (int c = 0; c < kMapWidth; ++c)
                if (!open[r][c])
                    cells[r][c] = -id;
    }
    void remove(int id)
    {
        for (auto &row : cells)
            for (int &cell : row)
                if (std::abs(cell) == id)
                    cell = 0;
    }
    bool operator==(const Board &board) const
    {
        for (int y = 0; y < kMapHeight; ++y)
            for (int x = 0; x < kMapWidth; ++x)
                if (cells[y][x] != board.at(y, x))
                    return false;
        return true;
    }
};

// Plays random games the way the server does and feeds one player's replica the
// messages it would receive. The replica must match the server after every step.
static void test_replica_matches_server(int rounds)
{
    int kills = 0, deaths = 0, games = 0;
    for (int seed = 0; seed < rounds; ++seed)
    {
        std::mt19937 rng(static_cast<unsigned>(seed));
        Board server;
        PlainBoard plain;
        std::map<int, std::pair<int, int>> heads;
        Replica replica;
        const int self = 1 + seed % 4;
        bool watching = false, alive = true;
        auto spawn = [&](int id) {
            auto spot = server.find_spawn(rng);
            if (!spot)
                return;
            std::string hello = "p" + std::to_string(id) + " " + std::to_string(id) + " " + std::to_string(spot->first) +
                                " " + std::to_string(spot->second);
            if (id == self)
            {
                std::string names;
                for (const auto &[other, head] : heads)
                    names += "p" + std::to_string(other) + " " + std::to_string(other) + " ";
                replica.load_names(names);
                CHECK(replica.load_self(hello));
                CHECK(replica.load_board(server.serialize()));
                watching = true;
            }
            else if (watching)
                replica.apply(hello);
            server.claim_start(id, spot->first, spot->second);
            for (int y = spot->first - 2; y <= spot->first + 2; ++y)
                for (int x = spot->second - 2; x <= spot->second + 2; ++x)
                    plain.cells[y][x] = -id;
            heads[id] = *spot;
        };
        for (int step = 0; step < 1500 && alive; ++step)
        {
            const int id = 1 + static_cast<int>(rng() % 5);
            if (!heads.count(id))
            {
                if (rng() % 20 == 0 && (id != self || step > 200))
                    spawn(id);
            }
            else
            {
                auto [y, x] = heads[id];
                static const int dy[] = {-1, 1, 0, 0}, dx[] = {0, 0, -1, 1};
                int ny = y, nx = x;
                // Avoid suicide most of the time so that trails grow.
                for (int attempt = 0; attempt < 6; ++attempt)
                {
                    int d = static_cast<int>(rng() % 4);
                    ny = y + dy[d];
                    nx = x + dx[d];
                    if (Board::playable(ny, nx) && server.at(ny, nx) != id)
                        break;
                }
                Outcome outcome = server.move(id, ny, nx);
                plain.move(id, ny, nx);
                if (watching)
                {
                    bool ok = id == self ? replica.move_self(ny, nx)
                                         : replica.apply("p " + std::to_string(id) + " " + std::to_string(ny) + " " +
                                                         std::to_string(nx));
                    alive = !(outcome.result == MoveResult::Died && id == self) &&
                            !(outcome.result == MoveResult::Killed && outcome.victim == self);
                    CHECK(ok == alive);
                }
                heads[id] = {ny, nx};
                int gone = outcome.result == MoveResult::Died ? id : outcome.victim;
                if (gone)
                {
                    server.remove(gone);
                    plain.remove(gone);
                    heads.erase(gone);
                    (outcome.result == MoveResult::Died ? deaths : kills)++;
                    if (watching && alive)
                        replica.apply("leave " + std::to_string(gone) + " -1 -1");
                }
            }
            if (!(plain == server))
            {
                std::cerr << "board breaks the rules: seed " << seed << " step " << step << "\n";
                ++failures;
                break;
            }
            if (watching && !same(server, replica.board()))
            {
                std::cerr << "replica differs: seed " << seed << " step " << step << "\n";
                ++failures;
                break;
            }
        }
        games += watching;
    }
    CHECK(games > rounds / 2 && kills > rounds / 8 && deaths > rounds / 8); // the simulation covers the interesting cases
}

static void test_replica_rejects_garbage()
{
    Replica replica;
    CHECK(!replica.load_self("") && !replica.load_self("a 11 5 5") && !replica.load_self("a 1 -1 5"));
    CHECK(replica.load_self("a 1 50 50"));
    CHECK(!replica.load_board("1 2 3"));
    std::string cells;
    for (int i = 0; i < kMapHeight * kMapWidth; ++i)
        cells += "0 ";
    CHECK(replica.load_board(cells));
    for (const char *text : {"", "x", "x 99 1 1", "x 0 1 1", "x -3 1 1", "x 2 y z", "leave 2 -1 -1", "x 2 99999 1"})
        CHECK(replica.apply(text));
    CHECK(replica.players().size() == 1 && replica.scores().at(1) == 25);
    static int view[kMapHeight][kMapWidth];
    replica.render(view);
    CHECK(view[50][50] == kHeadOffset + 1 && view[50][51] == -1);
}

// usage: unit [number of simulated games]
int main(int argc, char **argv)
{
    test_start_territory();
    test_loop_captures_interior();
    test_capture_takes_enclosed_enemy_cells();
    test_capture_against_the_edge();
    test_deaths();
    test_kill();
    test_remove();
    test_spawn();
    test_parsing();
    test_replica_matches_server(argc > 1 ? std::atoi(argv[1]) : 150);
    test_replica_rejects_garbage();
    std::cout << (failures ? "FAILED" : "unit tests passed") << std::endl;
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
