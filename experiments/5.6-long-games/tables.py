"""The long games of § 5.6: this experiment's cycles, with links to the published recordings."""
import json
from pathlib import Path

from markdown import n, table

RECORDINGS = Path(__file__).resolve().parents[2] / "site-docs/assets/system/long-games/manifest.json"
RESULTS = {"2048-long": "Tile 128, score 852", "sokoban-long": "Both puzzles solved, 20 pushes",
           "snake-long": "Length 10, then the wall", "pong-long": "Two points, 12 paddle bounces",
           "tetris-long": "20 pieces, 8 lines, score 800", "snake-leds-long": "Length 10, then the wall; LEDs blink"}


def check(records):
    """The recordings show the machine that was measured."""
    problems = []
    for game in json.loads(RECORDINGS.read_text())["games"]:
        r = records[game["name"]]["result"]
        if (r["cycles"], r["instructions"], r["presentations"]) != (game["cycles"], game["instructions"], game["frames"]):
            problems.append(f"{game['name']}: the published recording has other cycles, instructions or frames")
        if r["setupViolations"]:
            problems.append(f"{game['name']}: setup violations")
    return problems


def long_games(records):
    rows = []
    for game in json.loads(RECORDINGS.read_text())["games"]:
        name, r = game["name"], records[game["name"]]["result"]
        link = f"[`{name}`](../../simulator/?recording=../assets/system/long-games/{game['playlist']})"
        milliseconds = r["cycles"] * records[name]["fields"]["period"] / 1e9
        rows.append([link, r["presentations"] - 1, r["presentations"], RESULTS[name], n(r["cycles"]), n(r["instructions"]), f"{milliseconds:.2f} ms"])
    lines = table(["Recording", "Updates", "Frames", "Result", "Cycles", "Instructions", "Simulated time"], rows)
    return lines.replace("| --- | ---: | ---: | ---: |", "| --- | ---: | ---: | --- |", 1)


TABLES = {"long-games": long_games}
