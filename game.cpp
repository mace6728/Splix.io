#include "game.h"

#include <charconv>
#include <cstdlib>
#include <sstream>

namespace splix
{
bool Board::playable(int y, int x)
{
    return y >= 0 && y < kPlayHeight && x >= 0 && x < kPlayWidth;
}

void Board::set(int y, int x, int value)
{
    const int before = cells_[y][x];
    cells_[y][x] = value;
    if (before == value)
        return;
    for (int id : {std::abs(before), std::abs(value)})
        if (id <= kMaxPlayers)
            settled_[id] = false;
}

Outcome Board::move(int id, int y, int x)
{
    if (!playable(y, x) || cells_[y][x] == id)
        return {MoveResult::Died};

    const int target = cells_[y][x];
    if (target == -id)
    {
        capture(id);
        return {MoveResult::Moved};
    }
    set(y, x, id);
    if (target > 0)
        return {MoveResult::Killed, target};
    return {MoveResult::Moved};
}

void Board::capture(int id)
{
    if (id <= kMaxPlayers && settled_[id])
        return;

    // Flood from the edges through cells that are not this player's.
    // Whatever the flood cannot reach is enclosed.
    bool outside[kMapHeight][kMapWidth] = {};
    std::vector<std::pair<int, int>> stack;
    auto visit = [&](int y, int x) {
        if (y < 0 || y >= kMapHeight || x < 0 || x >= kMapWidth || outside[y][x] || std::abs(cells_[y][x]) == id)
            return;
        outside[y][x] = true;
        stack.push_back({y, x});
    };
    for (int y = 0; y < kMapHeight; ++y)
    {
        visit(y, 0);
        visit(y, kMapWidth - 1);
    }
    for (int x = 0; x < kMapWidth; ++x)
    {
        visit(0, x);
        visit(kMapHeight - 1, x);
    }
    while (!stack.empty())
    {
        auto [y, x] = stack.back();
        stack.pop_back();
        visit(y - 1, x);
        visit(y + 1, x);
        visit(y, x - 1);
        visit(y, x + 1);
    }
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            if (!outside[y][x])
                set(y, x, -id);
    if (id <= kMaxPlayers)
        settled_[id] = true;
}

void Board::claim_start(int id, int y, int x)
{
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx)
            if (playable(y + dy, x + dx))
                set(y + dy, x + dx, -id);
}

void Board::remove(int id)
{
    for (int y = 0; y < kMapHeight; ++y)
        for (int x = 0; x < kMapWidth; ++x)
            if (std::abs(cells_[y][x]) == id)
                set(y, x, 0);
}

std::optional<std::pair<int, int>> Board::find_spawn(std::mt19937 &rng) const
{
    constexpr int kMargin = 20;
    std::vector<std::pair<int, int>> clear, free;
    for (int y = kMargin; y < kMapHeight - kMargin; ++y)
        for (int x = kMargin; x < kMapWidth - kMargin; ++x)
        {
            if (cells_[y][x] != 0)
                continue;
            free.push_back({y, x});
            bool all_empty = true;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    all_empty = all_empty && cells_[y + dy][x + dx] == 0;
            if (all_empty)
                clear.push_back({y, x});
        }
    const auto &options = clear.empty() ? free : clear;
    if (options.empty())
        return std::nullopt;
    return options[std::uniform_int_distribution<size_t>(0, options.size() - 1)(rng)];
}

std::string Board::serialize() const
{
    std::string out;
    out.reserve(kMapHeight * (kMapWidth * 2 + 1));
    for (const auto &row : cells_)
    {
        for (int cell : row)
        {
            out += std::to_string(cell);
            out += ' ';
        }
        out += '\n';
    }
    return out;
}

std::optional<int> parse_int(const std::string &text)
{
    int value = 0;
    const char *end = text.data() + text.size();
    auto [ptr, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc() || ptr != end)
        return std::nullopt;
    return value;
}

std::optional<Position> parse_position(const std::string &text)
{
    std::istringstream in(text);
    std::string fields[3], extra;
    if (!(in >> fields[0] >> fields[1] >> fields[2]) || in >> extra)
        return std::nullopt;
    auto id = parse_int(fields[0]), y = parse_int(fields[1]), x = parse_int(fields[2]);
    if (!id || !y || !x)
        return std::nullopt;
    return Position{*id, *y, *x};
}

std::string clean_name(const std::string &raw)
{
    std::istringstream in(raw);
    std::string name;
    in >> name;
    std::string printable;
    for (unsigned char c : name)
        if (c >= 0x20 && c != 0x7f && printable.size() < 19)
            printable += static_cast<char>(c);
    return printable.empty() ? "player" : printable;
}
} // namespace splix
