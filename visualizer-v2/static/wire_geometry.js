"use strict";

(function exportWireGeometry(root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.CircuitWireGeometry = api;
}(typeof globalThis !== "undefined" ? globalThis : this, () => {
  const EPSILON = 1e-9;

  function samePoint(left, right) {
    return Math.abs(left.x - right.x) <= EPSILON
      && Math.abs(left.y - right.y) <= EPSILON;
  }

  function dedupePath(path) {
    const result = [];
    for (const point of path) {
      if (result.length === 0 || !samePoint(point, result[result.length - 1])) {
        result.push({ x: point.x, y: point.y });
      }
    }
    return result;
  }

  function horizontalDirection(pinPoint, boundaryPoint) {
    const dx = boundaryPoint.x - pinPoint.x;
    if (Math.abs(dx) <= EPSILON) return 0;
    return dx > 0 ? 1 : -1;
  }

  function routeForward(start, end) {
    const dx = end.x - start.x;
    if (dx > 10) return dedupePath([start, { x: end.x, y: start.y }, end]);
    const midX = (start.x + end.x) / 2;
    return dedupePath([start, { x: midX, y: start.y }, { x: midX, y: end.y }, end]);
  }

  function turnaroundChannelY(start, end, clearance, bounds) {
    if (Math.abs(start.y - end.y) > EPSILON) return (start.y + end.y) / 2;

    let direction = -1;
    if (bounds && Number.isFinite(bounds.y) && Number.isFinite(bounds.h)) {
      const roomAbove = start.y - bounds.y;
      const roomBelow = bounds.y + bounds.h - start.y;
      direction = roomBelow > roomAbove ? 1 : -1;
    }
    return start.y + direction * clearance;
  }

  // The pin-to-boundary stubs have a physical direction. A connection that
  // must travel back across that direction first continues outward, turns 90
  // degrees, and only then crosses to the other endpoint. This prevents the
  // route from drawing back over its own source or sink stub.
  function routeBetweenHorizontalStubs({
    sourcePinPoint,
    sourceBoundaryPoint,
    sinkPinPoint,
    sinkBoundaryPoint,
    bounds = null,
  }) {
    const sourceDirection = horizontalDirection(sourcePinPoint, sourceBoundaryPoint);
    const sinkDirection = horizontalDirection(sinkPinPoint, sinkBoundaryPoint);
    const dx = sinkBoundaryPoint.x - sourceBoundaryPoint.x;
    const flowDirection = Math.abs(dx) <= EPSILON ? 0 : (dx > 0 ? 1 : -1);

    if (sourceDirection === 0 || sinkDirection === 0 || flowDirection === 0) {
      return routeForward(sourceBoundaryPoint, sinkBoundaryPoint);
    }

    const sourceNeedsTurn = flowDirection !== sourceDirection;
    const sinkNeedsTurn = flowDirection === sinkDirection;
    if (!sourceNeedsTurn && !sinkNeedsTurn) {
      return routeForward(sourceBoundaryPoint, sinkBoundaryPoint);
    }

    const sourceStubLength = Math.abs(sourceBoundaryPoint.x - sourcePinPoint.x);
    const sinkStubLength = Math.abs(sinkBoundaryPoint.x - sinkPinPoint.x);
    const clearance = Math.max(sourceStubLength, sinkStubLength, EPSILON) * 1.5;
    const sourceEscape = sourceNeedsTurn
      ? {
        x: sourceBoundaryPoint.x + sourceDirection * clearance,
        y: sourceBoundaryPoint.y,
      }
      : sourceBoundaryPoint;
    const sinkEscape = sinkNeedsTurn
      ? {
        x: sinkBoundaryPoint.x + sinkDirection * clearance,
        y: sinkBoundaryPoint.y,
      }
      : sinkBoundaryPoint;
    const channelY = turnaroundChannelY(sourceEscape, sinkEscape, clearance, bounds);

    return dedupePath([
      sourceBoundaryPoint,
      sourceEscape,
      { x: sourceEscape.x, y: channelY },
      { x: sinkEscape.x, y: channelY },
      sinkEscape,
      sinkBoundaryPoint,
    ]);
  }

  // Forward routes bend at the stub of their sink, so every signal that enters
  // a column of parts would run up or down on one line. Signals that would lie
  // over one another get a track each, side by side in the free space left of
  // the column (the left-edge algorithm of channel routing). `routes` are
  // { wire, points, spacing }; `boxes` are the parts the tracks must not enter.
  // Returns new points for the routes that move, by index.
  function separateTracks(routes, boxes) {
    const moved = new Map();
    const bends = [];
    routes.forEach((route, index) => {
      const points = route.points;
      if (points.length !== 3) return;
      const [start, bend, end] = points;
      if (Math.abs(bend.x - end.x) > EPSILON || Math.abs(bend.y - start.y) > EPSILON || bend.x <= start.x) return;
      bends.push({ index, wire: route.wire, spacing: route.spacing, start: start.x, x: end.x,
        top: Math.min(bend.y, end.y), bottom: Math.max(bend.y, end.y) });
    });
    bends.sort((a, b) => a.x - b.x || a.top - b.top);
    const right = boxes.map((box) => ({ x: box.x + box.w, top: box.y, bottom: box.y + box.h }));

    for (let first = 0; first < bends.length;) {
      // One channel: uprights closer together than a track.
      let last = first + 1;
      while (last < bends.length && bends[last].x - bends[last - 1].x < bends[first].spacing / 2) last += 1;
      const channel = bends.slice(first, last);
      first = last;
      if (channel.length < 2) continue;

      // The branches of one signal that meet are one upright.
      const uprights = [];
      const open = new Map();
      for (const bend of channel.sort((a, b) => a.top - b.top || a.bottom - b.bottom)) {
        const joined = open.get(bend.wire);
        if (joined && bend.top <= joined.bottom + EPSILON) {
          joined.bottom = Math.max(joined.bottom, bend.bottom);
          joined.bends.push(bend);
        } else {
          const upright = { top: bend.top, bottom: bend.bottom, bends: [bend] };
          open.set(bend.wire, upright);
          uprights.push(upright);
        }
      }
      const ends = [];
      for (const upright of uprights) {
        let track = ends.findIndex((bottom) => bottom < upright.top - EPSILON);
        if (track < 0) track = ends.length;
        ends[track] = upright.bottom;
        upright.track = track;
      }
      if (ends.length < 2) continue;

      const x = Math.min(...channel.map((bend) => bend.x));
      const top = Math.min(...uprights.map((upright) => upright.top));
      const bottom = Math.max(...ends);
      let room = Math.min(...channel.map((bend) => x - bend.start));
      for (const box of right) {
        if (box.x < x - EPSILON && box.top < bottom && box.bottom > top) room = Math.min(room, x - box.x);
      }
      const step = Math.min(channel[0].spacing, room * 0.8 / (ends.length - 1));
      if (!(step > EPSILON)) continue;
      for (const upright of uprights) {
        if (!upright.track) continue;
        for (const bend of upright.bends) {
          const [start, , end] = routes[bend.index].points;
          const at = x - upright.track * step;
          moved.set(bend.index, dedupePath([start, { x: at, y: start.y }, { x: at, y: end.y }, end]));
        }
      }
    }
    return moved;
  }

  return {
    dedupePath,
    routeBetweenHorizontalStubs,
    separateTracks,
  };
}));
