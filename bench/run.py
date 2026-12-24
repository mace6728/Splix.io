"""Runs the load generator against one or more server builds and writes a CSV with every run.

  python3 bench/run.py                                       # ./server, about 2 minutes
  python3 bench/run.py --server before=old/server --server after=./server

Linux only. The generator gets one CPU to itself and the server gets the others.
"""
import argparse
import csv
import json
import os
import re
import resource
import signal
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIELDS = ["build", "rooms", "players", "run", "result", "moves_per_s", "expected", "delivered", "p50_us", "p99_us",
          "max_us", "server_cpu", "generator_cpu", "generator_lag_p99_us"]


def measure(server, rooms, args):
    cpus = sorted(os.sched_getaffinity(0))
    process = subprocess.Popen([server, "0"], stdout=subprocess.PIPE, text=True,
                               preexec_fn=lambda: os.sched_setaffinity(0, cpus[1:] or cpus))
    try:
        port = re.search(r"port (\d+)", process.stdout.readline())[1]
        command = [os.path.join(ROOT, "bench/loadgen"), "127.0.0.1", port, rooms, args.players, args.hz, args.seconds,
                   process.pid]
        done = subprocess.run([str(word) for word in command], capture_output=True, text=True, timeout=60,
                              preexec_fn=lambda: os.sched_setaffinity(0, cpus[:1]))
        if done.returncode:
            return {"result": done.stderr.strip().split("(")[0].removeprefix("loadgen: ").strip()}
        return {"result": "ok", **json.loads(done.stdout)}
    except subprocess.TimeoutExpired:
        return {"result": "timed out"}
    finally:
        process.send_signal(signal.SIGTERM)
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--server", action="append", metavar="NAME=PATH")
    parser.add_argument("--rooms", default="1,10,50,100,200")
    parser.add_argument("--players", type=int, default=10, help="players per room")
    parser.add_argument("--hz", type=float, default=10, help="moves per second per player; 10 is a client's normal speed")
    parser.add_argument("--seconds", type=float, default=3)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--output", default=os.path.join(ROOT, "benchmark.csv"))
    args = parser.parse_args()

    _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))
    servers = [entry.split("=", 1) for entry in args.server or ["current=" + os.path.join(ROOT, "server")]]
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "w", newline="") as file:
        writer = csv.DictWriter(file, FIELDS, restval="", lineterminator="\n")
        writer.writeheader()
        for run in range(1, args.runs + 1):  # interleaved, so that a slow spell on the machine hits every build
            for rooms in map(int, args.rooms.split(",")):
                for name, path in servers:
                    row = {"build": name, "rooms": rooms, "players": rooms * args.players, "run": run,
                           **measure(path, rooms, args)}
                    writer.writerow(row)
                    file.flush()
                    print(" ".join(f"{key}={row[key]}" for key in FIELDS if row.get(key, "") != ""), flush=True)


if __name__ == "__main__":
    sys.exit(main())
