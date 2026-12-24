"""Draws latency.svg and cpu.svg from the CSV written by run.py.

  python3 bench/plot.py [benchmark.csv [output folder]]

Each point is the median of the runs. A load is left out for a build if any of its runs failed.
"""
import csv
import math
import os
import statistics
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COLORS = ["#257de0", "#f47230", "#00b894"]
INK, MUTED, GRID = "#191919", "#666666", "#e4e4e4"
WIDTH, HEIGHT = 760, 400
LEFT, RIGHT, TOP, BOTTOM = 70, 190, 76, 52


def text(x, y, content, size=12, fill=MUTED, anchor="start", weight="normal"):
    return (f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{fill}" text-anchor="{anchor}" '
            f'font-weight="{weight}">{content}</text>')


def chart(path, title, subtitle, series, ticks, scale, label):
    """series: {build: {players: value}}; ticks: y values; scale: value -> number that is spaced evenly."""
    loads = sorted({x for points in series.values() for x in points})
    low, high = scale(ticks[0]), scale(ticks[-1])
    px = lambda x: LEFT + 20 + (math.log10(x / loads[0]) / math.log10(loads[-1] / loads[0])) * (WIDTH - LEFT - RIGHT - 40)
    py = lambda y: HEIGHT - BOTTOM - (scale(y) - low) / (high - low) * (HEIGHT - TOP - BOTTOM)
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {WIDTH} {HEIGHT}" font-family="system-ui, sans-serif" '
           f'role="img" aria-label="{title}">', f'<rect width="{WIDTH}" height="{HEIGHT}" fill="#ffffff"/>',
           text(20, 28, title, 16, INK, weight="600"), text(20, 48, subtitle)]
    for tick in ticks:
        out.append(f'<line x1="{LEFT}" x2="{WIDTH - RIGHT}" y1="{py(tick):.1f}" y2="{py(tick):.1f}" stroke="{GRID}"/>')
        out.append(text(LEFT - 8, py(tick) + 4, label(tick), anchor="end"))
    for load in loads:
        out.append(text(px(load), HEIGHT - BOTTOM + 20, f"{load:,}", anchor="middle"))
    out.append(text((LEFT + WIDTH - RIGHT) / 2, HEIGHT - 10, "players (10 per room, 10 moves per second each)", anchor="middle"))

    ends = []
    for color, (name, points) in zip(COLORS, series.items()):
        places = [(px(x), py(y)) for x, y in sorted(points.items())]
        out.append(f'<polyline points="{" ".join(f"{x:.1f},{y:.1f}" for x, y in places)}" fill="none" stroke="{color}" '
                   'stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>')
        out += [f'<circle cx="{x:.1f}" cy="{y:.1f}" r="4.5" fill="{color}" stroke="#ffffff" stroke-width="2"/>' for x, y in places]
        ends.append([places[-1][1], color, name, label(points[max(points)]), max(points)])
    # Name the lines at the right, in the order in which they end, without overlaps.
    ends.sort(key=lambda end: end[0])
    y = TOP
    for wanted, color, name, value, load in ends:
        y = max(y, min(wanted, HEIGHT - BOTTOM - 80))
        x = WIDTH - RIGHT + 14
        out.append(f'<circle cx="{x}" cy="{y - 4:.1f}" r="4.5" fill="{color}"/>')
        out.append(text(x + 10, y, name, 12, INK, weight="600"))
        out.append(text(x + 10, y + 15, f"{value} at {load:,}"))
        y += 40
    out.append("</svg>\n")
    with open(path, "w", newline="\n") as file:
        file.write("\n".join(out))


def main():
    source = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "benchmark.csv")
    folder = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(os.path.abspath(source))
    with open(source) as file:
        rows = list(csv.DictReader(file))
    latency, cpu = {}, {}
    for build in dict.fromkeys(row["build"] for row in rows):
        for players in sorted({int(row["players"]) for row in rows}):
            runs = [row for row in rows if row["build"] == build and int(row["players"]) == players]
            if all(row["result"] == "ok" for row in runs):
                latency.setdefault(build, {})[players] = statistics.median(float(row["p99_us"]) for row in runs) / 1000
                cpu.setdefault(build, {})[players] = statistics.median(float(row["server_cpu"]) for row in runs)
    worst = max(max(points.values()) for points in latency.values())
    chart(os.path.join(folder, "latency.svg"), "Time for a move to reach the other players",
          "99th percentile, logarithmic scale, lower is better. A line ends where the server fails at the next load.", latency,
          [10 ** e for e in range(0, max(1, math.ceil(math.log10(worst))) + 1)], math.log10, lambda ms: f"{ms:,.0f} ms")
    most = max(max(points.values()) for points in cpu.values())
    step = 0.5 if most > 1 else 0.25
    chart(os.path.join(folder, "cpu.svg"), "Server CPU use", "CPU cores, lower is better. A line ends where the server fails at the next load.", cpu,
          [i * step for i in range(math.ceil(most / step) + 1)], float, lambda cores: f"{cores:.2f}")


if __name__ == "__main__":
    main()
