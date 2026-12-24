"""Runs the real client in a pseudo-terminal against the real server."""
import fcntl
import os
import pty
import signal
import struct
import subprocess
import termios
import threading
import time
import unittest

from test_server import ROOT, ServerTest

CLIENT = os.environ.get("SPLIX_CLIENT", os.path.join(ROOT, "client"))


class Terminal:
    def __init__(self, port):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 60, 160, 0, 0))
        env = dict(os.environ, TERM="xterm-256color", LANG="C.UTF-8")
        self.process = subprocess.Popen([CLIENT, "127.0.0.1", str(port)], stdin=slave, stdout=slave, stderr=slave,
                                        env=env, start_new_session=True)
        os.close(slave)
        self.output = b""
        self.lock = threading.Lock()
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        while True:
            try:
                data = os.read(self.master, 65536)
            except OSError:
                return
            with self.lock:
                self.output += data

    def press(self, keys):
        os.write(self.master, keys.encode())

    def wait_for(self, text, timeout=10):
        """Waits until `text` is drawn, then forgets the output up to and including it."""
        deadline = time.monotonic() + timeout
        while True:
            with self.lock:
                before, found, after = self.output.partition(text.encode())
                if found:
                    self.output = after
                    return
            if time.monotonic() > deadline or self.process.poll() is not None:
                raise AssertionError(f"{text!r} never appeared; client exit code {self.process.poll()}; "
                                     f"last output {before[-1500:]!r}")
            time.sleep(0.02)

    def close(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGKILL)
        self.process.wait()
        self.reader.join(5)
        os.close(self.master)


class ClientTest(ServerTest):
    def enter_game(self, name):
        terminal = Terminal(self.port)
        self.open.append(terminal)
        terminal.wait_for("Enter your name")
        terminal.press(name + "\n")
        terminal.wait_for("Create a new room")
        return terminal

    def test_play_die_and_play_again(self):
        t = self.enter_game("alice")
        t.press("\n")
        t.wait_for("Enter room id")
        t.press("12\n")
        t.wait_for("Create Room")
        t.press("\n")
        t.wait_for("Enter Game")
        for _ in range(2):
            t.press("\n")
            t.wait_for("Position:")
            watcher = self.player(12, "watcher")
            self.assertIn("alice 1", watcher.names)
            # The client moves right by itself, ten cells a second.
            first = watcher.recv().split()
            second = watcher.recv().split()
            self.assertEqual(first[:2], ["alice", "1"])
            self.assertEqual((int(second[2]) - int(first[2]), int(second[3]) - int(first[3])), (0, 1))
            # Nobody steers, so it runs off the right edge of the map.
            t.wait_for("You died!", 20)
            watcher.close()
            t.wait_for("Enter Game", 10)
        self.assertIsNone(t.process.poll())

    def test_name_longer_than_the_buffer(self):
        t = self.enter_game("x" * 60)
        t.press("\n")
        t.wait_for("Enter room id")
        t.press("123456789\n")
        t.wait_for("Create Room")
        t.press("\n")
        t.wait_for("Enter Game")
        self.assertEqual(self.lobby("probe").rooms, ["1234 1"])


# unittest would otherwise run the inherited server tests a second time.
for name in dir(ServerTest):
    if name.startswith("test_"):
        setattr(ClientTest, name, None)
del ServerTest

if __name__ == "__main__":
    unittest.main()
