// Times one capture(): the flood fill that follows a closed trail, and the shortcut
// taken when none of the player's cells changed.
#include <chrono>
#include <cstdio>

#include "../game.h"

int main()
{
    splix::Board board;
    std::mt19937 rng(1);
    for (int id = 1; id <= splix::kMaxPlayers; ++id)
    {
        auto spot = board.find_spawn(rng);
        board.claim_start(id, spot->first, spot->second);
    }
    auto time = [&](bool changed, int rounds) {
        auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i)
        {
            if (changed)
                board.set(2, 2, 1); // player 1 gains a cell
            board.capture(1);
            if (changed)
                board.set(2, 2, 0);
        }
        std::chrono::duration<double, std::micro> elapsed = std::chrono::steady_clock::now() - begin;
        return elapsed.count() / rounds;
    };
    const double full = time(true, 5000), shortcut = time(false, 5000000);
    std::printf("{\"capture_us\": %.1f, \"unchanged_us\": %.4f}\n", full, shortcut);
}
