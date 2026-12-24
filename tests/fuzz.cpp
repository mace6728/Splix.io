// libFuzzer target: feeds arbitrary bytes to everything that parses network input.
#include <cstdint>
#include <cstdlib>
#include <string>

#include "../game.h"
#include "../replica.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const std::string empty_board = splix::Board().serialize();
    std::string text(reinterpret_cast<const char *>(data), size);

    splix::parse_int(text);
    std::string name = splix::clean_name(text);
    if (name.empty() || name.size() > 19 || name.find(' ') != std::string::npos)
        abort();

    splix::Replica fresh;
    fresh.load_names(text);
    if (fresh.load_self(text))
        fresh.load_board(text);

    // One message per line, as server and as client.
    splix::Board board;
    splix::Replica replica;
    replica.load_self("me 1 50 50");
    replica.load_board(empty_board);
    size_t begin = 0;
    for (int lines = 0; begin < text.size() && lines < 64; ++lines)
    {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(begin, end - begin);
        begin = end + 1;
        if (auto position = splix::parse_position(line); position && position->id >= 1 && position->id <= splix::kMaxPlayers)
            board.move(position->id, position->y, position->x);
        if (!replica.apply(line))
            break;
    }
    static int view[splix::kMapHeight][splix::kMapWidth];
    replica.render(view);
    return 0;
}
