"use strict";

const assert = require("node:assert/strict");
const path = require("node:path");

const geometry = require(path.join(
  __dirname,
  "..",
  "..",
  "visualizer-v2",
  "static",
  "wire_geometry.js",
));

function direction(start, end) {
  const dx = end.x - start.x;
  const dy = end.y - start.y;
  if (dx > 0 && dy === 0) return "right";
  if (dx < 0 && dy === 0) return "left";
  if (dy > 0 && dx === 0) return "down";
  if (dy < 0 && dx === 0) return "up";
  return "none";
}

function opposite(left, right) {
  return (left === "left" && right === "right")
    || (left === "right" && right === "left")
    || (left === "up" && right === "down")
    || (left === "down" && right === "up");
}

function assertNoImmediateReversal(points) {
  for (let index = 1; index + 1 < points.length; index += 1) {
    assert.equal(
      opposite(direction(points[index - 1], points[index]), direction(points[index], points[index + 1])),
      false,
      `path reverses immediately at point ${index}: ${JSON.stringify(points)}`,
    );
  }
}

function branch(sourcePinPoint, sourceBoundaryPoint, sinkPinPoint, sinkBoundaryPoint) {
  const route = geometry.routeBetweenHorizontalStubs({
    sourcePinPoint,
    sourceBoundaryPoint,
    sinkPinPoint,
    sinkBoundaryPoint,
    bounds: { x: 0, y: 0, w: 100, h: 100 },
  });
  return geometry.dedupePath([
    sourcePinPoint,
    sourceBoundaryPoint,
    ...route.slice(1),
    sinkPinPoint,
  ]);
}

function main() {
  const forward = branch(
    { x: 10, y: 20 }, { x: 15, y: 20 },
    { x: 90, y: 40 }, { x: 85, y: 40 },
  );
  assertNoImmediateReversal(forward);
  assert.deepEqual(forward.slice(0, 3), [
    { x: 10, y: 20 },
    { x: 15, y: 20 },
    { x: 85, y: 20 },
  ]);

  const leftward = branch(
    { x: 80, y: 40 }, { x: 85, y: 40 },
    { x: 20, y: 60 }, { x: 15, y: 60 },
  );
  assertNoImmediateReversal(leftward);
  assert.ok(leftward[2].x > leftward[1].x, "leftward route must escape right first");
  assert.ok(
    leftward[leftward.length - 2].x < leftward[leftward.length - 1].x,
    "left-side sink must be approached from farther left",
  );

  const rightward = branch(
    { x: 20, y: 40 }, { x: 15, y: 40 },
    { x: 80, y: 60 }, { x: 85, y: 60 },
  );
  assertNoImmediateReversal(rightward);
  assert.ok(rightward[2].x < rightward[1].x, "rightward route must escape left first");
  assert.ok(
    rightward[rightward.length - 2].x > rightward[rightward.length - 1].x,
    "right-side sink must be approached from farther right",
  );

  const shortStubTurnaround = branch(
    { x: 80, y: 40 }, { x: 80.5, y: 40 },
    { x: 20, y: 60 }, { x: 19.5, y: 60 },
  );
  assertNoImmediateReversal(shortStubTurnaround);
  assert.ok(
    shortStubTurnaround[2].x > shortStubTurnaround[1].x,
    "a short leftward stub must still escape right first",
  );

  const levelTurnaround = branch(
    { x: 80, y: 50 }, { x: 85, y: 50 },
    { x: 20, y: 50 }, { x: 15, y: 50 },
  );
  assertNoImmediateReversal(levelTurnaround);
  assert.ok(levelTurnaround.some((point) => point.y !== 50), "level turnaround needs a perpendicular lane");

  separateTracks();
}

// Uprights (x, top, bottom) of a route.
function uprights(points) {
  return points.slice(1).map((point, index) => [points[index], point])
    .filter(([a, b]) => a.x === b.x && a.y !== b.y)
    .map(([a, b]) => ({ x: a.x, top: Math.min(a.y, b.y), bottom: Math.max(a.y, b.y) }));
}

function separateTracks() {
  const forward = (wire, y, sinkY, x = 60) => ({ wire, spacing: 2, points: [{ x: 10, y }, { x, y }, { x, y: sinkY }] });
  const routes = [forward("a", 10, 50), forward("b", 20, 60), forward("c", 70, 90), forward("a", 10, 30)];
  const place = (boxes) => {
    const moved = geometry.separateTracks(routes, boxes);
    return routes.map((route, index) => moved.get(index) || route.points);
  };
  const drawn = place([{ x: 30, y: 0, w: 20, h: 100 }]);
  drawn.forEach((points, index) => {
    assertNoImmediateReversal(points);
    assert.deepEqual(points[0], routes[index].points[0], "a route keeps its source");
    assert.deepEqual(points[points.length - 1], routes[index].points[2], "a route keeps its sink");
    assert.ok(uprights(points).every((run) => run.x > 50 && run.x <= 60), "a track stays in the free gutter");
  });
  const [a, b, c, again] = drawn.map((points) => uprights(points)[0].x);
  assert.notEqual(a, b, "two signals side by side in height need two tracks");
  assert.equal(a, again, "the branches of one signal stay on one track");
  assert.equal(c, 60, "a signal clear of the others needs no other track");
  // A narrow gutter draws the tracks closer together, never inside a part.
  const tight = place([{ x: 30, y: 0, w: 29, h: 100 }]);
  assert.ok(tight.every((points) => uprights(points).every((run) => run.x > 59)));
  assert.notEqual(uprights(tight[0])[0].x, uprights(tight[1])[0].x);
  // A route that turns round, and a straight one, are left alone.
  assert.equal(geometry.separateTracks([{ wire: "a", spacing: 2, points: [{ x: 0, y: 0 }, { x: 9, y: 0 }] }], []).size, 0);
}

main();
