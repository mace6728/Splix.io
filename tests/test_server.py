"""Black-box tests: a real server process, spoken to over real sockets."""
import os
import random
import re
import resource
import signal
import socket
import subprocess
import threading
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVER = os.environ.get("SPLIX_SERVER", os.path.join(ROOT, "server"))


class Lobby:
    """The TCP side of a client."""

    def __init__(self, port, name="bot"):
        self.sock = socket.create_connection(("127.0.0.1", port), 5)
        self.sock.settimeout(5)
        self.file = self.sock.makefile("rb")
        if name is not None:
            self.send(name)
            self.rooms = self.read_list()

    def send(self, line):
        self.sock.sendall(line.encode() + b"\n")

    def read_line(self):
        return self.file.readline().decode().rstrip("\n")

    def read_list(self):
        return [self.read_line() for _ in range(int(self.read_line()))]

    def join(self, room):
        self.send(str(room))
        return self.read_list()

    def start(self):
        self.send("start")
        return int(self.read_line())

    def closed(self):
        try:
            return self.file.read(1) == b""
        except ConnectionError:
            return True

    def close(self):
        self.file.close()
        self.sock.close()


class Player:
    """A client in a running game."""

    def __init__(self, port, room=1, name="bot"):
        self.lobby = Lobby(port, name)
        self.lobby.join(room)
        self.enter()

    def enter(self):
        udp_port = self.lobby.start()
        assert udp_port, "game is full"
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.settimeout(5)
        self.udp.connect(("127.0.0.1", udp_port))
        self.udp.send(b"ack")
        self.names = self.recv()
        _, self.id, self.y, self.x = self.recv().split()
        self.id, self.y, self.x = int(self.id), int(self.y), int(self.x)
        self.board = [[int(c) for c in row.split()] for row in self.recv().splitlines()]

    def recv(self):
        return self.udp.recv(65535).decode()

    def say(self, text):
        self.udp.send(text.encode())

    def move(self, dy, dx):
        self.y += dy
        self.x += dx
        self.say(f"{self.id} {self.y} {self.x}")

    def close(self):
        self.udp.close()
        self.lobby.close()


class ServerTest(unittest.TestCase):
    def setUp(self):
        self.server = subprocess.Popen([SERVER, "0"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.port = int(re.search(r"port (\d+)", self.server.stdout.readline())[1])
        self.open = []

    def tearDown(self):
        for item in self.open:
            item.close()
        self.server.send_signal(signal.SIGTERM)
        try:
            _, err = self.server.communicate(timeout=20)
        except subprocess.TimeoutExpired:
            self.server.kill()
            _, err = self.server.communicate()
            self.fail("server did not stop: " + err)
        # Also catches sanitizer reports when SPLIX_SERVER is a sanitizer build.
        self.assertEqual((self.server.returncode, err), (0, ""))

    def lobby(self, name="bot"):
        self.open.append(Lobby(self.port, name))
        return self.open[-1]

    def player(self, room=1, name="bot"):
        self.open.append(Player(self.port, room, name))
        return self.open[-1]

    def assert_alive(self):
        self.lobby("probe")

    # Lobby

    def test_rooms_and_members(self):
        a = self.lobby("alice")
        self.assertEqual(a.rooms, [])
        self.assertEqual(a.join(7), ["alice"])
        b = self.lobby("bob")
        self.assertEqual(b.rooms, ["7 1"])
        self.assertEqual(b.join(7), ["alice", "bob"])
        b.send("Return to Room Selection")
        self.assertEqual(b.read_list(), ["7 1"])
        a.send("Return to Room Selection")
        self.assertEqual(a.read_list(), [])

    def test_disconnect_removes_member_and_room(self):
        a, b = self.lobby("a"), self.lobby("b")
        a.join(1)
        b.join(1)
        a.close()
        time.sleep(0.2)
        self.assertEqual(self.lobby("c").rooms, ["1 1"])
        b.close()
        time.sleep(0.2)
        self.assertEqual(self.lobby("d").rooms, [])

    def test_same_name_twice(self):
        a, b = self.lobby("same"), self.lobby("same")
        a.join(1)
        b.join(1)
        a.close()
        time.sleep(0.2)
        self.assertEqual(self.lobby("c").join(1), ["same", "c"])

    def test_messages_split_and_merged(self):
        a = self.lobby(None)
        for byte in b"alice\n":
            a.sock.sendall(bytes([byte]))
            time.sleep(0.01)
        self.assertEqual(a.read_list(), [])
        b = self.lobby(None)
        b.sock.sendall(b"bob\r\n5\nReturn to Room Selection\n5\n")
        self.assertEqual([b.read_list() for _ in range(4)], [[], ["bob"], [], ["bob"]])

    def test_bad_room_ids_disconnect_only_that_client(self):
        for bad in ["abc", "", "-1", "1000000", "99999999999999999999", "1 2", "1e3"]:
            with self.subTest(bad):
                a = self.lobby()
                a.send(bad)
                self.assertTrue(a.closed())
        self.assert_alive()

    def test_oversized_line(self):
        a = self.lobby(None)
        a.sock.sendall(b"x" * 5000)
        self.assertTrue(a.closed())
        self.assert_alive()

    def test_random_bytes(self):
        rng = random.Random(1)
        for _ in range(200):
            sock = socket.create_connection(("127.0.0.1", self.port), 5)
            try:
                for _ in range(rng.randrange(1, 5)):
                    sock.sendall(rng.choice([rng.randbytes(rng.randrange(1, 300)), b"\n", b"1\n", b"start\n", b"\0\n"]))
            except ConnectionError:
                pass
            sock.close()
        self.assert_alive()

    def test_more_than_1024_connections(self):
        # select() cannot handle descriptors above 1023; the server must not depend on it.
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        if hard != resource.RLIM_INFINITY and hard < 4096:
            self.skipTest("file descriptor limit too low")
        resource.setrlimit(resource.RLIMIT_NOFILE, (4096, hard))
        self.addCleanup(resource.setrlimit, resource.RLIMIT_NOFILE, (soft, hard))
        resource.prlimit(self.server.pid, resource.RLIMIT_NOFILE, (4096, hard))
        for _ in range(1100):
            self.lobby()
        self.assertEqual(self.open[-1].join(3), ["bot"])

    # Game

    def test_joining(self):
        a = self.player(name="alice")
        self.assertEqual((a.names, a.id), ("alice 1 ", 1))
        self.assertEqual({len(row) for row in a.board}, {100})
        self.assertEqual(len(a.board), 100)
        b = self.player(name="bob")
        self.assertEqual((b.names, b.id), ("alice 1 bob 2 ", 2))
        self.assertEqual(sum(row.count(-1) for row in b.board), 25)
        self.assertEqual(b.board[a.y][a.x], -1)
        self.assertEqual(a.recv(), f"bob 2 {b.y} {b.x}")

    def test_moves_reach_others_in_the_room_only(self):
        a, b = self.player(1, "a"), self.player(1, "b")
        other = self.player(2, "c")
        a.recv()
        b.move(0, 1)
        self.assertEqual(a.recv(), f"b 2 {b.y} {b.x}")
        other.udp.settimeout(0.2)
        self.assertRaises(TimeoutError, other.recv)
        b.udp.settimeout(0.2)
        self.assertRaises(TimeoutError, b.recv)

    def test_quit_returns_to_the_room_and_id_is_reused(self):
        a, b = self.player(name="a"), self.player(name="b")
        a.recv()
        for _ in range(12):  # more games than there are ids
            b.say(f"{b.id} -1 -1")
            self.assertEqual(b.lobby.read_list(), ["a", "b"])
            self.assertEqual(a.recv(), "b 2 -1 -1")
            self.assertEqual(a.recv(), "leave 2 -1 -1")
            a.say(f"{a.id} {a.y} {a.x}")  # keep alive
            b.enter()
            self.assertEqual(b.id, 2)
            a.recv()

    def test_running_into_own_trail(self):
        a = self.player()
        for dx in [1, 1, 1, 1, -1]:
            a.move(0, dx)
        self.assertEqual(a.lobby.read_list(), ["bot"])

    def test_killing_frees_the_victims_cells(self):
        a, b = self.player(name="a"), self.player(name="b")
        a.recv()
        for _ in range(4):
            b.move(0, 1)
        time.sleep(0.1)
        a.say(f"{a.id} {b.y} {b.x}")  # the server trusts positions; see DESIGN.md
        self.assertEqual(b.recv(), f"a 1 {b.y} {b.x}")
        self.assertEqual(b.lobby.read_list(), ["a", "b"])
        a.say(f"{a.id} {a.y} {a.x}")
        c = self.player(name="c")
        self.assertEqual(c.id, 2)
        self.assertEqual(sum(row.count(2) + row.count(-2) for row in c.board), 0)

    def test_silent_player_is_removed(self):
        a = self.player(name="a")
        b = self.player(name="b")
        a.recv()
        stop = threading.Event()

        def keep_alive():
            while not stop.wait(0.3):
                a.say(f"{a.id} {a.y} {a.x}")

        thread = threading.Thread(target=keep_alive)
        thread.start()
        try:
            self.assertEqual(a.recv(), "leave 2 -1 -1")
            self.assertEqual(b.lobby.read_list(), ["a", "b"])
        finally:
            stop.set()
            thread.join()

    def test_disconnect_during_a_game(self):
        a, b = self.player(name="a"), self.player(name="b")
        a.recv()
        b.lobby.close()
        self.assertEqual(a.recv(), "leave 2 -1 -1")

    def test_client_that_never_says_hello(self):
        a = self.lobby("a")
        a.join(1)
        self.assertGreater(a.start(), 0)
        a.close()
        self.assert_alive()

    def test_eleventh_player_is_refused(self):
        players = [self.player(name=f"p{i}") for i in range(10)]
        self.assertEqual(sorted(p.id for p in players), list(range(1, 11)))
        late = self.lobby("late")
        late.join(1)
        self.assertEqual(late.start(), 0)
        self.assertEqual(len(late.read_list()), 11)

    def test_bad_datagrams_are_ignored(self):
        a, b = self.player(name="a"), self.player(name="b")
        a.recv()
        rng = random.Random(2)
        for text in ["", "x", "1", "2 3", "2 a b", "2 1 1 1", "1 50 50", "99 1 1", "2 99999999999 1", "\0" * 200, "9" * 5000]:
            b.say(text)
        for _ in range(200):
            b.udp.send(rng.randbytes(rng.randrange(0, 80)))
        b.move(0, 1)
        self.assertEqual(a.recv(), f"b 2 {b.y} {b.x}")

    def test_out_of_range_positions(self):
        for y, x in [(99999, 99999), (-1, 5), (98, 5), (5, 98), (2147483647, -2147483648)]:
            with self.subTest((y, x)):
                a = self.player()
                a.say(f"{a.id} {y} {x}")
                self.assertEqual(len(a.lobby.read_list()), 1)
                a.close()
                time.sleep(0.1)

    def test_strangers_cannot_move_a_player(self):
        a, b = self.player(name="a"), self.player(name="b")
        a.recv()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as stranger:
            stranger.sendto(b"2 -1 -1", ("127.0.0.1", b.udp.getpeername()[1]))
        b.move(0, 1)
        self.assertEqual(a.recv(), f"b 2 {b.y} {b.x}")

    def test_many_players_coming_and_going(self):
        """Concurrent joins, moves, deaths and disconnects; most useful under a thread sanitizer."""
        errors = []

        def play(seed):
            rng = random.Random(seed)
            try:
                for _ in range(4):
                    p = Player(self.port, rng.randrange(3), f"p{seed}")
                    p.udp.setblocking(False)
                    for _ in range(rng.randrange(5, 40)):
                        try:
                            p.move(*rng.choice([(0, 1), (0, -1), (1, 0), (-1, 0)]))
                            while p.udp.recv(65535):
                                pass
                        except (BlockingIOError, ConnectionRefusedError):
                            pass
                        time.sleep(0.005)
                    p.close()
            except Exception as error:  # reported by the main thread
                errors.append(repr(error))

        threads = [threading.Thread(target=play, args=(i,)) for i in range(16)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(errors, [])
        time.sleep(0.2)
        self.assertEqual(self.lobby("probe").rooms, [])


if __name__ == "__main__":
    unittest.main()
