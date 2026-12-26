"""The tables of § 5.7, and the short games of § 5.6."""
from markdown import n, table

GAMES = {"bringup": "Bring-up", "2048-short": "2048", "sokoban-short": "Sokoban", "snake-short": "Snake",
         "pong-short": "Pong", "tetris-short": "Tetris", "snake-leds-short": "Snake with LEDs"}
MACHINES = ("games-machine", "games-machine-two-bus", "games-machine-registered-bridge")
MEMORIES = ("sram", "ff", "dram", "cached-sram", "cached-ff", "cached-dram")
SHORT = (("2048-short", "game-2048", "Four 2s in the top row", "LEFT"),
         ("sokoban-short", "game-sokoban", "Player, crate and goal in a row", "RIGHT"),
         ("snake-short", "game-snake", "Food two cells ahead", "UPDATE, UPDATE"),
         ("pong-short", "game-pong", "Ball one step from the right paddle", "UPDATE, UPDATE"),
         ("tetris-short", "game-tetris", "Bottom row missing four cells, an I piece above", "ACTION (hard drop)"),
         ("snake-leds-short", "game-snake-leds", "Head one cell from the wall", "UPDATE, UPDATE"))


def group(records, name):
    """The runs of one group as {game: {variant: result}}."""
    runs = {}
    for case, r in records.items():
        if case.startswith(name + "/"):
            _, game, variant = case.split("/")
            runs.setdefault(game, {})[variant] = r["result"]
    return runs


def seen(result):
    """What the player and the host see: every frame's content and the console."""
    frames = [{k: f[k] for k in ("sequence", "width", "height", "pixels", "known", "leds") if k in f} for f in result["frames"]]
    return frames, result["console"]


def check(records):
    problems = []
    for name in ("buses", "memories"):
        for game, variants in group(records, name).items():
            first = next(iter(variants.values()))
            problems += [f"{name}/{game}: {variant} shows other frames or text" for variant, r in variants.items() if seen(r) != seen(first)]
            if name == "memories":
                problems += [f"memories/{game}: {v} has setup violations" for v, r in variants.items() if r["setupViolations"]]
    return problems


def buses(records):
    rows = []
    for game, variants in sorted(group(records, "buses").items(), key=lambda g: list(GAMES).index(g[0])):
        one, two, registered = (variants[m]["cycles"] for m in MACHINES)
        rows.append([GAMES[game], n(one), n(two), n(registered),
                     *(f"+{n(c - one)} (+{(c / one - 1) * 100:.2f}%)" for c in (two, registered))])
    return table(["Game", "One bus", "Two buses", "Registered bridge", "Two buses vs one", "Registered vs one"], rows)


def memories(records):
    runs, rows = group(records, "memories"), []
    for game, title in GAMES.items():
        cycles = [runs[game][m]["cycles"] for m in MEMORIES]
        rows.append([title, n(cycles[0]), *(f"{n(c)} ({c / cycles[0]:.2f}×)" for c in cycles[1:])])
    return table(["Program", *(f"`{m}`" for m in MEMORIES)], rows)


def short_games(records):
    runs, rows = group(records, "memories"), []
    for game, scenario, board, presses in SHORT:
        r = runs[game]["sram"]
        microseconds = r["cycles"] * records[f"memories/{game}/sram"]["fields"]["period"] / 1e6
        rows.append([f"[`{scenario}`](../../simulator/?scenario={scenario})", board, presses, r["presentations"],
                     n(r["cycles"]), n(r["instructions"]), f"{microseconds:,.1f} µs"])
    return table(["Scenario", "Prepared board", "Presses", "Frames", "Cycles", "Instructions", "Simulated time"], rows, left=3)


def certificates(lines):
    """The printed lines of ComputerSystemTimingTest: a machine, then what limits it."""
    rows = []
    for line in lines:
        if line.startswith("limiting: "):
            limit = line.removeprefix("limiting: ").split(": ")[0].removeprefix("DUT.")
            rows[-1]["limit"] = limit.replace(".input.", " input ").replace(".output.", " output ")
        elif line.startswith("not certified"):
            rows[-1]["certified"] = False
        elif line.count("\t") >= 3:
            machine, memory, status, period, *_ = line.split("\t")
            rows.append({"machine": machine, "memory": memory, "period": int(period), "certified": status == "safe-under-contracts"})
    return rows


def clocks(records):
    unit, embedded = (certificates(records[f"clock/{p}"]["result"]) for p in ("unit", "embedded"))
    rows = []
    for u, e in zip(unit, embedded, strict=True):
        assert (u["machine"], u["memory"]) == (e["machine"], e["memory"])
        name = [f"`{u['machine']}`", u["memory"]]
        if u["certified"] and e["certified"]:
            rows.append([*name, u["period"], f"{e['period']:,} ps", f"{1e6 / e['period']:.0f} MHz", e["limit"]])
        else:
            rows.append([*name, "not certified", "not certified", "", "a state-dependent combinational cycle (see below)"])
    lines = table(["Machine", "Memory", "Unit profile (ticks)", "Embedded profile", "Embedded clock", "Limiting path (embedded)"], rows, left=2)
    return lines.replace("| ---: |\n", "| --- |\n", 1)


TABLES = {"short-games": short_games, "buses": buses, "memories": memories, "clocks": clocks}
