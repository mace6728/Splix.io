# Design

What the server and client do, why they are built this way, and what they do not handle. Measurements are at the end.

## Goals

- Up to 10 players per room see each other's moves without noticeable delay. A player moves 10 times a second, or 30 with the speed boost.
- Nothing a client sends can crash the server or disturb other rooms.
- The server and every client agree on who owns each cell.

Not goals: accounts, saved scores, cheat prevention, encryption.

## Overview

```mermaid
flowchart LR
    subgraph client
        UI[ncurses screens] --> R1[Replica]
        L[listener thread] -->|inbox| R1
        R1 --> B1[Board]
    end
    subgraph server
        P[lobby thread<br>poll] --> C[clients and rooms<br>lobby mutex]
        T[one thread per player<br>in a game] --> G[one Game per room<br>its own mutex]
        G --> B2[Board]
    end
    UI <-->|TCP: names, rooms, start| P
    UI -->|UDP: moves| T
    G -->|UDP: everyone's moves| L
```

`Board` (`game.cpp`) holds the rules and does no I/O. The server and the client's `Replica` both use it, so the two cannot disagree about a rule. They used to have separate copies, which treated the edge of the map differently.

## Protocol

### TCP, one line per message

| State | Client sends | Server replies |
|---|---|---|
| Naming | name | room list |
| Choosing a room | room id, 0 to 999999 | member list |
| Choosing a room | `Return to Room Selection` | room list |
| In a room | `Return to Room Selection` | room list |
| In a room | `start` | UDP port, or `0` and the member list if the game is full |
| Playing | nothing | member list, when the game ends for this player |

A list is a line with the number of entries, then one line per entry. Rooms are `id members`. Any other message, or a line over 256 bytes, ends the connection.

### UDP, one message per datagram

| Direction | Message | Meaning |
|---|---|---|
| to server | anything | hello; tells the server the client's address |
| to client | `name id name id ...` | players in the game, the new one included |
| to client | `name id y x` | the new player's own id and starting point |
| to client | 100 rows of 100 numbers | the board before the new player's territory is placed |
| to server | `id y x` | a move; `-1 -1` quits |
| to client | `name id y x` | another player's move, or a new player |
| to client | `leave id -1 -1` | a player is gone; clear their cells |

On the board, 0 is empty, `id` is that player's trail and `-id` is their territory.

The three datagrams that start a game are sent while the game is locked, so no other player's move can come between the snapshot and the moves that follow it.

## Server

**Lobby thread.** A `poll` loop owns the listening socket and all TCP reads. TCP replies never block: a client that does not read its replies is disconnected. `poll` replaced `select`, which cannot handle file descriptors above 1023.

**Session threads.** Each player in a game has a thread that waits on that player's UDP socket. The socket is bound before the port number is sent, so the first datagram cannot arrive too early, and it is connected to the first sender, so the kernel drops datagrams from anyone else. A player who sends nothing for 1 second is removed.

**Locks.** There are two kinds:

- `lobby_mutex_` guards clients, rooms and the thread count.
- Each `Game` has a mutex for its board and players.

A thread that needs both takes the lobby mutex first. Session threads never hold a game mutex while taking the lobby mutex, so a deadlock is not possible.

**Ending a session.** A player may be killed by another player's thread. That thread takes the victim off the board, tells the others and shuts down the victim's socket for reading. The victim's own thread wakes up, closes the socket and sends the member list. Only the owner closes a socket, because a closed descriptor's number can be reused at once.

One detail cost a bug during development. After such a shutdown, `poll` keeps reporting the UDP socket as readable, but a non-blocking `recv` returns `EAGAIN` rather than 0. The thread must check whether its session has ended even when no data arrives, or it spins forever.

**Shutting down.** `SIGINT` and `SIGTERM` write to a pipe that the lobby thread polls. It drops every client and waits for the session threads to finish.

## Capturing territory

When a player returns to their territory, the server floods the board from its edges through every cell that is not theirs. What the flood cannot reach is enclosed and becomes theirs.

The flood visits up to 10,000 cells, and it used to run on every step inside a player's own territory. Its result depends only on which cells are that player's, so `Board` records when nothing about them has changed since the last flood and skips it. The simulation in `tests/unit.cpp` compares every step against a plain implementation without the shortcut.

## Decisions and their costs

| Decision | Alternative | Why | Cost |
|---|---|---|---|
| Threads for games, `poll` for the lobby | One event loop for everything | Kept from the original design; each session reads as straight-line code | One thread per player |
| UDP for moves | TCP | A lost packet does not hold up the ones behind it | A lost move leaves a gap in a client's board that nothing repairs |
| Send moves, not the board | Send the board every tick | About 15 bytes instead of 20 KB or more | Clients must run the same rules and see the same order |
| The client applies its own move at once | Wait for the server | No input delay | See the first limit below |
| The server trusts positions | Accept only neighbouring cells | After a lost packet, a strict check would reject every later move | A modified client can teleport |

## Known limits

- Two players' moves can reach the server in a different order from the one a client saw, because clients apply their own moves first. Boards can then differ by a few cells until those cells are captured or cleared.
- The board snapshot is one datagram of 20 to 40 KB. Outside loopback it is split into many IP fragments, and losing any of them makes the client give up on joining after 2 seconds. It belongs on TCP.
- IPv4 only.

## Testing

| What | How |
|---|---|
| Rules | Unit tests, and 150 random games checked cell by cell after every step: `Board` against a plain implementation, and the client's `Replica` against the server's `Board` |
| Server | 21 black-box tests over real sockets: split and merged messages, malformed input, 1,100 connections, disconnects during a game, full rooms, 16 clients joining and leaving at random |
| Client | The real program in a pseudo-terminal, playing against the real server |
| Parsers | A libFuzzer target covering everything that reads network input |

CI runs the tests three times: normally, with the address and undefined behaviour sanitizers, and with the thread sanitizer. It also fuzzes for a minute.

## Measurements

`bench/loadgen` plays as many clients at once. Each bot walks round the inside edge of its own territory 10 times a second, and the generator records how long each move takes to reach the other nine players in the room. Three builds of the server were compared:

1. **one lock**: the hardened server with a single mutex for everything (commit `Harden the server`). This is not the original course version, which had almost no locking.
2. **skip unchanged captures**: the same, without needless flood fills.
3. **lock per room**: the current version.

![99th percentile latency by number of players for the three builds](latency.svg)

![Server CPU use by number of players for the three builds](cpu.svg)

Median of three runs of 3 seconds each:

| Players | | one lock | skip unchanged captures | lock per room |
|---:|---|---:|---:|---:|
| 500 | p50 | 234 ms | 0.2 ms | 0.2 ms |
| | p99 | 1,328 ms | 22 ms | 3 ms |
| | messages delivered | 95% | 100% | 100% |
| 1,000 | p50 | failed | 1.0 ms | 0.2 ms |
| | p99 | failed | 74 ms | 4 ms |
| | messages delivered | failed | 100% | 100% |
| 2,000 | p50 | failed | failed | 1.3 ms |
| | p99 | failed | failed | 64 ms |
| | messages delivered | failed | failed | 100% |

"Failed" means that in all three runs the server fell so far behind that it removed players for being idle.

- **The flood fill was the first bottleneck.** One takes about 110 µs, and the check that replaces it about 4 ns. At 500 players the original needed one on each of 5,000 moves a second, all under one lock.
- **The lock was the second.** At 1,000 players both later builds use about one CPU core, but only one of them can spread the work over several.
- **At 2,000 players the generator is part of the result.** It is a single thread at 90% of its CPU, and its own moves were up to 12 ms late (99th percentile), so the server may do better than shown.
- **Below 500 players the builds have about the same delay.** Their 99th percentiles of 1 to 6 ms move around between runs and are mostly the test machine's scheduling.

The bots stay inside their territory, which was the worst case for the first build and is now the best case. A real player who leaves and returns still costs one flood per return.

Test machine: Intel Core Ultra 5 228V (8 cores), WSL 2 with Linux 6.6, g++ 13.3, client and server on the same machine over loopback. The generator had one CPU and the server the other seven. All runs are in [benchmark.csv](benchmark.csv). To repeat them for the current version, run `make bench`; to compare builds, pass `--server NAME=PATH` to `bench/run.py` once per build.
