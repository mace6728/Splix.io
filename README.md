# Splix.io

[![Build](https://github.com/mace6728/Splix.io/actions/workflows/build.yml/badge.svg)](https://github.com/mace6728/Splix.io/actions/workflows/build.yml)

A multiplayer terminal version of [Splix.io](https://splix.io/), written in C++20 with BSD sockets, threads and ncurses. It began as a network programming course project, forked from [currychang13/Splix.io](https://github.com/currychang13/Splix.io).

You start with a small territory. Leave it to draw a trail, and return to claim the area you enclosed. Cross another player's trail to remove them from the game.

The server handles **2,000 simulated players in 200 rooms on a laptop, with every message delivered** and half of all moves reaching the other players within 1.3 ms. A single lock and a needless flood fill used to stop it below 1,000:

![Time for a move to reach the other players, by number of players and server version](docs/latency.svg)

How it works, the protocol and all measurements: [docs/DESIGN.md](docs/DESIGN.md).

## Build

Linux or WSL, with `g++` 13 or later, `make` and the wide-character ncurses library:

```bash
sudo apt install g++ make libncurses-dev
make
```

## Play

Start the server, then one client per player, each in its own terminal of at least 100 × 50 characters:

```bash
./server
```

```bash
./client
```

Enter a name, then join a room or create one, and start the game from inside the room.

| Key | Action |
|---|---|
| Arrow keys or WASD | Move |
| F | Speed boost on/off (runs out, then needs to cool down) |
| G | Slow down on/off |
| Q | Quit the game |

To play over a network, give the client the server's IPv4 address: `./client 192.168.1.20`. Both programs also take a port: `./server 5000` and `./client 192.168.1.20 5000`. The default is TCP 12345. Each game also uses a UDP port chosen by the system for every player, so a firewall in front of the server must allow those too.

`./server -v` logs what clients do.

## Test

```bash
make test
```

This runs the unit tests, the server tests and the client in a pseudo-terminal. It needs Python 3. `make fuzz` fuzzes the parsers for a minute and needs clang.

To use a sanitizer, rebuild with it:

```bash
make clean
make test EXTRA="-g -fsanitize=address,undefined"
```

## Measure

```bash
make bench
```

This starts the server with 10 to 2,000 simulated players and writes `benchmark.csv`. `python3 bench/plot.py` draws the charts from it.

## Files

| File | Contents |
|---|---|
| `game.cpp`, `game.h` | Rules, used by both programs |
| `server.cpp` | Server: lobby, rooms and running games |
| `client.cpp` | Client: screens and the game loop |
| `replica.cpp`, `replica.h` | The client's copy of the game |
| `utils.cpp`, `header.h` | Client windows, rendering and networking |
| `tests/` | Unit, server and client tests, and the fuzz target |
| `bench/` | Load generator, benchmark runner and charts |
| `report.txt` | Original project report (Chinese) |
