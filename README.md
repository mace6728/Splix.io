# Splix.io

A multiplayer terminal version of [Splix.io](https://splix.io/), written in C++ with BSD sockets, pthreads and ncurses. A network programming course project, forked from [currychang13/Splix.io](https://github.com/currychang13/Splix.io).

You start with a small territory. Leave it to draw a trail, and return to claim the area you enclosed. A larger territory means a higher score.

## Build

Linux or WSL, with `g++`, `make` and the wide-character ncurses library:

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

The client connects to `127.0.0.1`. To play over a network, change `SERVER_IP` in `header.h` and rebuild. The server listens on TCP port 12345 and uses extra UDP ports for running games.

## How it works

- **TCP** carries what must arrive: names, the room list, room members and starting a game.
- **UDP** carries player positions and map updates during a game.
- Once a game starts, the server gives each player their own thread and guards shared game state with a mutex.

| File | Contents |
|---|---|
| `server.cpp` | Server: rooms, connections and game state |
| `client.cpp` | Client: screens and the game loop |
| `utils.cpp`, `header.h` | Client windows, rendering and networking |
| `report.txt` | Project report (Chinese) |
