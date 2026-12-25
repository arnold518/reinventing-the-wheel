"use strict";

const wireGeometry = window.CircuitWireGeometry;
if (!wireGeometry) throw new Error("Circuit wire geometry helpers failed to load");

const STATE_COLORS = {
  "1": [76, 175, 80],
  "0": [211, 47, 47],
  "X": [158, 158, 158],
  "Z": [3, 155, 229],
  mixed: [255, 193, 7],
};

const DEFAULT_COLOR = [61, 90, 128, 190];
const WIRE_STROKE_PIN_RATIO = 0.18;
const WIRE_TRACK_STROKE_RATIO = 3; // distance between the tracks of two signals, in strokes
const WIRE_STROKE_MAX_PX = 4;
const WIRE_HOVER_STROKE_MULTIPLIER = 1.7;
const WIRE_HOVER_STROKE_MIN_PX = 2;
const WIRE_HOVER_STROKE_MAX_PX = 7;
const WIRE_HIGHLIGHT_HALO_MIN_PX = 5;
const WIRE_HIGHLIGHT_HALO_EXTRA_PX = 3;
const WIRE_HIGHLIGHT_HALO_COLOR = "rgba(255, 255, 255, 0.55)";
const WIRE_HIT_PADDING_PX = 5;
const BUS_SLASH_LENGTH_STROKE_RATIO = 4;
const BUS_SLASH_MAX_ROUTE_RATIO = 0.2;
const SCREEN_CLIP_MARGIN_PX = 64;
const MAX_DIRECT_CANVAS_SIZE_PX = 100000;
const MAX_COMPONENT_FONT_PX = 96;
const TITLE_TEXT_PADDING_PX = 6;
const COMPONENT_TITLE_MIN_FONT_PX = 6;
const PIN_LABEL_MIN_FONT_PX = 6;
const COMPONENT_STROKE_BASE_PX = 1.5;
const COMPONENT_STROKE_ACTIVE_PX = 3.5;
const COMPONENT_STROKE_ACTIVE_MIN_PX = 1;
const COMPONENT_STROKE_MIN_PX = 0.35;
const COMPONENT_STROKE_MIN_ALPHA = 0.16;
const COMPONENT_STROKE_MAX_ALPHA = 0.78;
const COMPONENT_STROKE_FADE_START_PX = 6;
const COMPONENT_STROKE_FULL_SIZE_PX = 96;
const COMPONENT_TITLE_SEPARATOR_START_PX = 42;
const FOCUS_PADDING_PX = 28;
const FOCUS_ANIMATION_MIN_MS = 320;
const FOCUS_ANIMATION_MAX_MS = 700;
// Descendants narrower than one physical pixel cannot add resolvable detail.
// Keep their parent shell visible and reveal the exact internals again on zoom.
const COMPONENT_DESCEND_MIN_DEVICE_PX = 1;
const GRID_TARGET_PIXELS = 100;
const GRID_BACKGROUND_MINOR = "rgb(36, 41, 50)";
const GRID_BACKGROUND_MAJOR = "rgb(54, 62, 75)";
const GRID_COMPONENT_MINOR = "rgba(255, 255, 255, 0.08)";
const GRID_COMPONENT_MAJOR = "rgba(255, 255, 255, 0.16)";
const GRID_COMPONENT_MIN_SCREEN_SIZE = 36;
const REGISTER_GRID_COLS = 4;
const REGISTER_GRID_ROWS = 8;
const MEMORY_WORD_WINDOW_ROWS = 8;
const ROOT_RECT = { x: 50, y: 150, width: 800 };

const canvas = document.getElementById("circuit-canvas");
const ctx = canvas.getContext("2d", { alpha: false });
const tooltip = document.getElementById("tooltip");
const loading = document.getElementById("loading");
const embeddedView = window.self !== window.top;
const compactViewport = window.matchMedia("(max-width: 960px)");
document.body.classList.toggle("compact-view", embeddedView || compactViewport.matches);

const ui = {
  scenario: document.getElementById("scenario-select"),
  programControls: document.getElementById('program-controls'),
  programCore: document.getElementById('program-core'),
  programPolicy: document.getElementById('program-policy'),
  timing: document.getElementById('timing-select'),
  fidelity: document.getElementById('fidelity-select'),
  slider: document.getElementById("time-slider"),
  checkpointMarks: document.getElementById("checkpoint-marks"),
  checkpointTicks: document.getElementById("checkpoint-ticks"),
  playPause: document.getElementById("play-pause"),
  checkpointBack: document.getElementById("checkpoint-back"),
  stepBack: document.getElementById("step-back"),
  stepForward: document.getElementById("step-forward"),
  checkpointForward: document.getElementById("checkpoint-forward"),
  resetSim: document.getElementById("reset-sim"),
  timeLabel: document.getElementById("time-label"),
  statsLabel: document.getElementById("stats-label"),
  resetView: document.getElementById("reset-view"),
  zoomOut: document.getElementById("zoom-out"),
  zoomIn: document.getElementById("zoom-in"),
  undoLayout: document.getElementById("undo-layout"),
  redoLayout: document.getElementById("redo-layout"),
  resetLayout: document.getElementById("reset-layout"),
  saveLayout: document.getElementById("save-layout"),
  saveStatus: document.getElementById("save-status"),
  topbar: document.getElementById("topbar"),
  viewbar: document.getElementById("viewbar"),
  explorerToggle: document.getElementById("toggle-explorer"),
  explorerClose: document.getElementById("explorer-close"),
  inspectorToggle: document.getElementById("toggle-inspector"),
  deviceViews: document.getElementById("toggle-device-views"),
  explorerPanel: document.getElementById("component-explorer"),
  explorerViewport: document.getElementById("explorer-viewport"),
  explorerSpacer: document.getElementById("explorer-spacer"),
  explorerRows: document.getElementById("explorer-rows"),
  explorerSearch: document.getElementById("explorer-search"),
  explorerApply: document.getElementById("apply-profile"),
  explorerRevert: document.getElementById("revert-profile"),
  explorerStatus: document.getElementById("explorer-status"),
  explorerResizer: document.getElementById("explorer-resizer"),
  inspector: document.getElementById("inspector"),
  inspectorBody: document.querySelector("#inspector .inspector-body"),
  inspectorTitle: document.getElementById("inspector-title"),
  inspectorSubtitle: document.getElementById("inspector-subtitle"),
  inspectorPath: document.getElementById("inspector-path"),
  inspectorClose: document.getElementById("inspector-close"),
  componentAspect: document.getElementById("component-aspect"),
  componentAspectValue: document.getElementById("component-aspect-value"),
  componentColor: document.getElementById("component-color"),
  componentColorCode: document.getElementById("component-color-code"),
  selectionInfoSection: document.getElementById("selection-info-section"),
  selectionInfo: document.getElementById("selection-info"),
  componentPinsSection: document.getElementById("component-pins-section"),
  componentPins: document.getElementById("component-pins"),
  deviceSection: document.getElementById("device-inspector-section"),
  devicePreview: document.getElementById("device-preview"),
  deviceSummary: document.getElementById("device-summary"),
  memorySection: document.getElementById("memory-inspector-section"),
  memoryDetails: document.getElementById("memory-details"),
  memoryAddress: document.getElementById("memory-address"),
  memoryAddressForm: document.getElementById("memory-address-form"),
  memoryPagePrev: document.getElementById("memory-page-prev"),
  memoryPageNext: document.getElementById("memory-page-next"),
  memoryFollow: document.getElementById("memory-follow"),
  memoryPageSummary: document.getElementById("memory-page-summary"),
  typeStyleSection: document.getElementById("type-style-section"),
  layoutSection: document.getElementById("layout-section"),
  restoreTypeStyle: document.getElementById("restore-type-style"),
  restorePlacement: document.getElementById("restore-placement"),
  restoreChildrenLayout: document.getElementById("restore-children-layout"),
};

const app = {
  memoryPages: new Map(),
  memoryFollowing: new Map(),
  compactView: embeddedView || compactViewport.matches,
  inspectorOpen: false,
  dpr: 1,
  width: 1,
  height: 1,
  scenario: null,
  sessionId: null,
  profile: null,
  layoutKey: null,
  rootId: null,
  timestamps: [0],
  timestampCount: 1,
  checkpoints: [],
  layout: null,
  savedLayout: null,
  settings: {},
  stats: null,
  performanceMetrics: [],
  components: new Map(),
  pins: new Map(),
  wires: new Map(),
  componentStates: new Map(),
  componentOrder: [],
  pinOrder: [],
  wireOrder: [],
  wiresByOwner: new Map(),
  topologyEncoding: "complete-v1",
  loadedScopeIds: new Set(),
  pendingScopeIds: new Set(),
  topologyRequestInFlight: false,
  state: { pins: {}, wires: {}, index: 0, time: 0 },
  currentIndex: 0,
  requestedIndex: 0,
  stateRequestId: 0,
  componentStateRequestId: 0,
  stateRequestInFlight: false,
  camera: { offset: { x: 0, y: 0 }, zoom: 1 },
  cameraAnimation: null,
  playing: false,
  playbackInterval: 250,
  lastPlaybackTick: 0,
  hover: null,
  selection: null,
  selectionPath: new Set(),
  selectedComponentId: null,
  interaction: null,
  memoryScrollOffsets: new Map(),
  memoryScrollControls: [],
  geometryDirty: false,
  renderScheduled: false,
  layoutDirty: false,
  layoutHistory: {
    undo: [],
    redo: [],
    transactionBefore: null,
    transactionScope: null,
    limit: 100,
  },
  componentIndex: null,
  pinIndex: null,
  wireIndex: null,
  explorer: null,
};

function apiUrl(path) {
  const normalized = path.replace(/^\//, "");
  return new URL(normalized, document.baseURI).toString();
}

class SpatialHash {
  constructor(cellSize = 220) {
    this.cellSize = cellSize;
    this.cells = new Map();
    this.globalItems = [];
  }

  clear() {
    this.cells.clear();
    this.globalItems = [];
  }

  _key(x, y) {
    return `${x},${y}`;
  }

  _range(rect) {
    const minX = Math.floor(rect.x / this.cellSize);
    const minY = Math.floor(rect.y / this.cellSize);
    const maxX = Math.floor((rect.x + rect.w) / this.cellSize);
    const maxY = Math.floor((rect.y + rect.h) / this.cellSize);
    return { minX, minY, maxX, maxY, count: (maxX - minX + 1) * (maxY - minY + 1) };
  }

  insert(item, rect) {
    const range = this._range(rect);
    if (range.count > 2000) {
      this.globalItems.push(item);
      return;
    }
    for (let y = range.minY; y <= range.maxY; y += 1) {
      for (let x = range.minX; x <= range.maxX; x += 1) {
        const key = this._key(x, y);
        if (!this.cells.has(key)) this.cells.set(key, []);
        this.cells.get(key).push(item);
      }
    }
  }

  queryPoint(point) {
    const key = this._key(Math.floor(point.x / this.cellSize), Math.floor(point.y / this.cellSize));
    return [...(this.cells.get(key) || []), ...this.globalItems];
  }
}

function rgba(color, alphaOverride = null) {
  const a = alphaOverride == null ? (color[3] == null ? 1 : color[3] / 255) : alphaOverride;
  return `rgba(${color[0]}, ${color[1]}, ${color[2]}, ${a})`;
}

function darken(color, amount) {
  return [Math.max(0, color[0] - amount), Math.max(0, color[1] - amount), Math.max(0, color[2] - amount), color[3] ?? 255];
}

function valueColor(value) {
  if (!value || value.length === 0) return STATE_COLORS.X;
  const first = value[0];
  if ([...value].every((bit) => bit === first)) return STATE_COLORS[first] || STATE_COLORS.X;
  if (value.includes("X")) return STATE_COLORS.X;
  if (value.includes("Z")) return STATE_COLORS.Z;
  return STATE_COLORS.mixed;
}

function rectIntersects(a, b) {
  return a.x <= b.x + b.w && a.x + a.w >= b.x && a.y <= b.y + b.h && a.y + a.h >= b.y;
}

function intersectRect(a, b) {
  const x = Math.max(a.x, b.x);
  const y = Math.max(a.y, b.y);
  const right = Math.min(a.x + a.w, b.x + b.w);
  const bottom = Math.min(a.y + a.h, b.y + b.h);
  if (right < x || bottom < y) return null;
  return { x, y, w: right - x, h: bottom - y };
}

function padRect(rect, amount) {
  return { x: rect.x - amount, y: rect.y - amount, w: rect.w + amount * 2, h: rect.h + amount * 2 };
}

function clamp(value, min, max) {
  return Math.max(min, Math.min(max, value));
}

function pointInRect(point, rect, inflate = 0) {
  return point.x >= rect.x - inflate && point.x <= rect.x + rect.w + inflate
    && point.y >= rect.y - inflate && point.y <= rect.y + rect.h + inflate;
}

function unionRect(a, b) {
  if (!a) return { ...b };
  const x = Math.min(a.x, b.x);
  const y = Math.min(a.y, b.y);
  const right = Math.max(a.x + a.w, b.x + b.w);
  const bottom = Math.max(a.y + a.h, b.y + b.h);
  return { x, y, w: right - x, h: bottom - y };
}

function pointsBBox(points) {
  let minX = Infinity;
  let minY = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  for (const point of points) {
    minX = Math.min(minX, point.x);
    minY = Math.min(minY, point.y);
    maxX = Math.max(maxX, point.x);
    maxY = Math.max(maxY, point.y);
  }
  return { x: minX, y: minY, w: Math.max(0, maxX - minX), h: Math.max(0, maxY - minY) };
}

function distSq(a, b) {
  const dx = a.x - b.x;
  const dy = a.y - b.y;
  return dx * dx + dy * dy;
}

function screenToWorld(point) {
  return {
    x: point.x / app.camera.zoom + app.camera.offset.x,
    y: point.y / app.camera.zoom + app.camera.offset.y,
  };
}

function worldToScreen(point) {
  return {
    x: (point.x - app.camera.offset.x) * app.camera.zoom,
    y: (point.y - app.camera.offset.y) * app.camera.zoom,
  };
}

function screenClipBounds(margin = SCREEN_CLIP_MARGIN_PX) {
  return {
    minX: -margin,
    minY: -margin,
    maxX: app.width + margin,
    maxY: app.height + margin,
  };
}

function rectToScreenRect(rect) {
  const topLeft = worldToScreen({ x: rect.x, y: rect.y });
  return {
    x: topLeft.x,
    y: topLeft.y,
    w: rect.w * app.camera.zoom,
    h: rect.h * app.camera.zoom,
  };
}

function clipScreenRect(rect, margin = SCREEN_CLIP_MARGIN_PX) {
  if (!Number.isFinite(rect.x) || !Number.isFinite(rect.y) || !Number.isFinite(rect.w) || !Number.isFinite(rect.h)) {
    return null;
  }
  const bounds = screenClipBounds(margin);
  const left = Math.max(bounds.minX, Math.min(rect.x, rect.x + rect.w));
  const right = Math.min(bounds.maxX, Math.max(rect.x, rect.x + rect.w));
  const top = Math.max(bounds.minY, Math.min(rect.y, rect.y + rect.h));
  const bottom = Math.min(bounds.maxY, Math.max(rect.y, rect.y + rect.h));
  if (right < left || bottom < top) return null;
  return { x: left, y: top, w: right - left, h: bottom - top };
}

function zoomAtPoint(factor, screenPoint) {
  if (!Number.isFinite(factor) || factor <= 0) return;
  updateCameraAnimation(performance.now());
  // Accumulate quick clicks/wheel events against the pending destination,
  // but start each transition at the current pose, including a moved cursor.
  const baseZoom = app.cameraAnimation?.kind === "zoom"
    ? Math.exp(app.cameraAnimation.to.logZoom)
    : app.camera.zoom;
  const nextZoom = baseZoom * factor;
  if (!Number.isFinite(nextZoom) || nextZoom <= 0) return;
  animateCameraTo(nextZoom, screenToWorld(screenPoint), screenPoint, "zoom");
}

function viewRect() {
  return {
    x: app.camera.offset.x,
    y: app.camera.offset.y,
    w: app.width / app.camera.zoom,
    h: app.height / app.camera.zoom,
  };
}

function componentLayoutKey(component) {
  return component.layoutType || component.type;
}

// The layout key names one internal structure (memory geometry or policy
// variant), so placements saved under the bare type do not apply. Keep in step
// with _structure_keyed in visualizer-v2/server.py.
function structureKeyed(type, layoutKey) {
  if (layoutKey === type) return false;
  if (layoutKey.startsWith(`${type}[config-`)) return true;
  return type.startsWith("Cache") || type.startsWith("SRAM<") || type.startsWith("FFMemory")
    || type.startsWith("RV32IPredictionTable<") || type.startsWith("MemoryTimer<") || type.startsWith("ClockedCounter<")
    || type.startsWith("DRAMCommandControl<") || type.startsWith("NORFlashCommandControl<")
    || type === "RV32IPredictionEntry" || type === "RV32IBranchPredictor";
}

function getTypeLayoutFor(component) {
  const typeLayouts = app.layout.type_layouts || {};
  const baseLayout = { ...(typeLayouts[component.type] || {}) };
  const layoutKey = componentLayoutKey(component);
  if (structureKeyed(component.type, layoutKey)) {
    delete baseLayout.children;
  }
  if (component.type === "Rewire" && layoutKey !== component.type) {
    delete baseLayout.aspect_ratio;
    delete baseLayout.min_aspect_ratio;
  }
  let specializedLayout = layoutKey === component.type
    ? baseLayout
    : mergeLayout(baseLayout, typeLayouts[layoutKey] || {});
  const fingerprint = component.profileFingerprint;
  if (!fingerprint || fingerprint === "explicit") return specializedLayout;
  if (component.type === "Rewire" && layoutKey !== component.type) {
    const legacy = { ...(app.layout.profile_layouts?.[fingerprint]?.Rewire || {}) };
    delete legacy.aspect_ratio;
    delete legacy.min_aspect_ratio;
    specializedLayout = mergeLayout(specializedLayout, legacy);
  }
  const profileLayout = (((app.layout.profile_layouts || {})[fingerprint] || {})[layoutKey]) || {};
  return mergeLayout(specializedLayout, profileLayout);
}

function getLayoutFor(component) {
  if (component.depth === 0) {
    return getRootLayoutFor(component);
  }
  return getTypeLayoutFor(component);
}

function mergeLayout(base, override) {
  return {
    ...(base || {}),
    ...(override || {}),
    children: {
      ...(((base || {}).children) || {}),
      ...(((override || {}).children) || {}),
    },
  };
}

function getRootLayoutFor(component) {
  const typeLayout = getTypeLayoutFor(component);
  const rootLayout = (app.layout.root_layouts && app.layout.root_layouts[app.layoutKey]) || {};
  return mergeLayout(typeLayout, rootLayout);
}

function cloneJson(value) {
  return JSON.parse(JSON.stringify(value));
}

function layoutEquals(left, right) {
  return JSON.stringify(left || {}) === JSON.stringify(right || {});
}

function updateLayoutControls() {
  ui.undoLayout.disabled = app.layoutHistory.undo.length === 0;
  ui.redoLayout.disabled = app.layoutHistory.redo.length === 0;
}

function syncLayoutDirty(statusText = null) {
  app.layoutDirty = app.savedLayout ? !layoutEquals(app.layout, app.savedLayout) : Boolean(app.layout);
  if (statusText !== null) {
    ui.saveStatus.textContent = statusText;
  } else if (app.layoutDirty) {
    ui.saveStatus.textContent = "Unsaved layout";
  } else {
    ui.saveStatus.textContent = "";
  }
  updateLayoutControls();
}

function resetLayoutHistory() {
  app.layoutHistory.undo = [];
  app.layoutHistory.redo = [];
  app.layoutHistory.transactionBefore = null;
  app.layoutHistory.transactionScope = null;
  updateLayoutControls();
}

function pushUndoSnapshot(snapshot) {
  if (!snapshot || !app.layout || layoutEquals(snapshot, app.layout)) return false;
  const history = app.layoutHistory;
  if (!history.undo.length || !layoutEquals(history.undo[history.undo.length - 1], snapshot)) {
    history.undo.push(snapshot);
    if (history.undo.length > history.limit) history.undo.shift();
  }
  history.redo = [];
  updateLayoutControls();
  return true;
}

function beginLayoutTransaction(scope) {
  const history = app.layoutHistory;
  if (history.transactionBefore && history.transactionScope !== scope) {
    commitLayoutTransaction();
  }
  if (!history.transactionBefore) {
    history.transactionBefore = cloneJson(app.layout);
    history.transactionScope = scope;
  }
}

function commitLayoutTransaction(statusText = "Unsaved layout") {
  const history = app.layoutHistory;
  if (!history.transactionBefore) {
    syncLayoutDirty();
    return false;
  }
  const before = history.transactionBefore;
  history.transactionBefore = null;
  history.transactionScope = null;
  const changed = pushUndoSnapshot(before);
  syncLayoutDirty(changed ? statusText : null);
  return changed;
}

function recordLayoutChange(statusText, mutator) {
  commitLayoutTransaction();
  const before = cloneJson(app.layout);
  mutator();
  if (pushUndoSnapshot(before)) syncLayoutDirty(statusText);
  else syncLayoutDirty();
}

function applyLayoutSnapshot(snapshot, statusText) {
  app.layout = cloneJson(snapshot);
  app.settings = app.layout.default_settings || {};
  app.geometryDirty = true;
  app.hover = null;
  app.interaction = null;
  syncLayoutDirty(statusText);
  updateInspector();
  requestRender();
}

function undoLayoutChange() {
  commitLayoutTransaction();
  const history = app.layoutHistory;
  if (!history.undo.length) return;
  const current = cloneJson(app.layout);
  let previous = history.undo.pop();
  while (previous && layoutEquals(previous, app.layout) && history.undo.length) {
    previous = history.undo.pop();
  }
  if (!previous || layoutEquals(previous, app.layout)) {
    updateLayoutControls();
    return;
  }
  history.redo.push(current);
  if (history.redo.length > history.limit) history.redo.shift();
  applyLayoutSnapshot(previous, "Layout undone");
  updateLayoutControls();
}

function redoLayoutChange() {
  commitLayoutTransaction();
  const history = app.layoutHistory;
  if (!history.redo.length) return;
  const current = cloneJson(app.layout);
  let next = history.redo.pop();
  while (next && layoutEquals(next, app.layout) && history.redo.length) {
    next = history.redo.pop();
  }
  if (!next || layoutEquals(next, app.layout)) {
    updateLayoutControls();
    return;
  }
  history.undo.push(current);
  if (history.undo.length > history.limit) history.undo.shift();
  applyLayoutSnapshot(next, "Layout redone");
  updateLayoutControls();
}

function normalizeLayoutPayload(payload) {
  app.layout.schema_version = Number(app.layout.schema_version || 2);
  app.layout.type_layouts = app.layout.type_layouts || {};
  app.layout.profile_layouts = app.layout.profile_layouts || {};
  app.layout.root_layouts = app.layout.root_layouts || {};

  const instanceRootLayout = payload.rootId
    && app.layout.instance_layouts
    && app.layout.instance_layouts[payload.rootId];
  if (instanceRootLayout && !app.layout.root_layouts[app.layoutKey]) {
    app.layout.root_layouts[app.layoutKey] = cloneJson(instanceRootLayout);
  }

  const scenarioRootLayout = app.layout.root_layouts[payload.scenario];
  if (app.layoutKey !== payload.scenario && scenarioRootLayout && !app.layout.root_layouts[app.layoutKey]) {
    app.layout.root_layouts[app.layoutKey] = cloneJson(scenarioRootLayout);
  }
}

function typeLayoutEntryFor(componentType) {
  if (!app.layout.type_layouts) app.layout.type_layouts = {};
  if (!app.layout.type_layouts[componentType]) app.layout.type_layouts[componentType] = {};
  return app.layout.type_layouts[componentType];
}

function profileLayoutEntryFor(component) {
  const fingerprint = component.profileFingerprint;
  if (!fingerprint || fingerprint === "explicit") return null;
  if (!app.layout.profile_layouts) app.layout.profile_layouts = {};
  if (!app.layout.profile_layouts[fingerprint]) app.layout.profile_layouts[fingerprint] = {};
  const profile = app.layout.profile_layouts[fingerprint];
  const layoutKey = componentLayoutKey(component);
  if (!profile[layoutKey]) profile[layoutKey] = {};
  return profile[layoutKey];
}

function colorToHex(color) {
  const rgb = color || DEFAULT_COLOR;
  return `#${rgb.slice(0, 3).map((value) => clamp(Math.round(Number(value) || 0), 0, 255).toString(16).padStart(2, "0")).join("")}`;
}

function hexToRgb(hex) {
  const match = /^#?([0-9a-f]{6})$/i.exec(hex || "");
  if (!match) return null;
  const raw = match[1];
  return [0, 2, 4].map((index) => parseInt(raw.slice(index, index + 2), 16));
}

function normalizeHexColor(value) {
  const match = /^#?([0-9a-f]{6})$/i.exec((value || "").trim());
  return match ? `#${match[1].toLowerCase()}` : null;
}

function updateColorInputs(hex) {
  ui.componentColor.value = hex;
  ui.componentColorCode.value = hex;
  ui.componentColorCode.classList.remove("invalid");
}

function getChildLayout(parent, child) {
  const parentLayout = getLayoutFor(parent);
  return (((parentLayout || {}).children || {})[child.name]) || {};
}

function childEntryFor(parent, child) {
  if (parent.depth === 0) {
    if (!app.layout.root_layouts) app.layout.root_layouts = {};
    if (!app.layout.root_layouts[app.layoutKey]) app.layout.root_layouts[app.layoutKey] = {};
    const parentLayout = app.layout.root_layouts[app.layoutKey];
    if (!parentLayout.children) parentLayout.children = {};
    if (!parentLayout.children[child.name]) parentLayout.children[child.name] = {};
    return parentLayout.children[child.name];
  }

  const profileLayout = profileLayoutEntryFor(parent);
  if (profileLayout) {
    if (!profileLayout.children) profileLayout.children = {};
    if (!profileLayout.children[child.name]) profileLayout.children[child.name] = {};
    return profileLayout.children[child.name];
  }

  const parentLayoutKey = componentLayoutKey(parent);
  if (!app.layout.type_layouts[parentLayoutKey]) app.layout.type_layouts[parentLayoutKey] = {};
  const parentLayout = app.layout.type_layouts[parentLayoutKey];
  if (!parentLayout.children) parentLayout.children = {};
  if (!parentLayout.children[child.name]) parentLayout.children[child.name] = {};
  return parentLayout.children[child.name];
}

function contentRect(component) {
  const titleHeight = component.rect.w * component.titleBarRatio;
  const marginX = component.rect.w * component.boundaryRatio;
  return {
    x: component.rect.x + marginX,
    y: component.rect.y + titleHeight,
    w: component.rect.w - 2 * marginX,
    h: component.rect.h - titleHeight,
  };
}

function requireChildLayout(parent, child) {
  const layout = getChildLayout(parent, child);
  const relPos = layout.rel_pos;
  const relWidth = layout.rel_width;
  const validRelPos = Array.isArray(relPos)
    && relPos.length >= 2
    && Number.isFinite(Number(relPos[0]))
    && Number.isFinite(Number(relPos[1]));
  const validRelWidth = relWidth != null && Number.isFinite(Number(relWidth));
  if (!validRelPos || !validRelWidth) {
    const fingerprint = parent.profileFingerprint;
    const scope = parent.depth === 0
      ? `root_layouts.${app.layoutKey}`
      : fingerprint && fingerprint !== "explicit"
        ? `profile_layouts.${fingerprint}.${componentLayoutKey(parent)}`
        : `type_layouts.${componentLayoutKey(parent)}`;
    throw new Error(`Missing layout for ${scope}.children.${child.name}; reload to let the server regenerate layout.json.`);
  }
  return layout;
}

function componentSettings(component) {
  const layout = getLayoutFor(component);
  component.titleBarRatio = Number(layout.title_bar_ratio ?? app.settings.title_bar_ratio ?? 0.15);
  component.fontWidthRatio = Number(layout.font_width_ratio ?? app.settings.font_width_ratio ?? 0.18);
  component.boundaryRatio = Number(layout.boundary_area_ratio ?? app.settings.boundary_area_ratio ?? 0.055);
  component.pinSizeRatio = Number(layout.pin_size_ratio ?? app.settings.pin_size_ratio ?? 0.10);
}

function minAspectFor(component) {
  const value = Number(component.minAspectRatio ?? 0.1);
  return Number.isFinite(value) && value > 0 ? value : 0.1;
}

function aspectFor(component, rawValue, fallback) {
  const value = Number(rawValue);
  return Math.max(minAspectFor(component), Number.isFinite(value) && value > 0 ? value : fallback);
}

function computeGeometry() {
  if (!app.rootId || !app.layout) return;

  app.componentOrder.forEach((component) => componentSettings(component));

  const root = app.components.get(app.rootId);
  const rootLayout = getLayoutFor(root);
  const rootWidth = ROOT_RECT.width;
  const rootAspect = aspectFor(root, rootLayout.aspect_ratio ?? root.baseAspectRatio ?? root.aspectRatio, 0.75);
  const rootBaseColor = root.baseColor || root.color || DEFAULT_COLOR;
  root.aspectRatio = rootAspect;
  root.color = rootLayout.color || rootBaseColor;
  root.rect = {
    x: ROOT_RECT.x,
    y: ROOT_RECT.y,
    w: rootWidth,
    h: rootWidth * rootAspect,
  };

  function layoutChildren(parent) {
    for (const childId of parent.childIds) {
      const child = app.components.get(childId);
      if (!child) continue;
      const childOwnLayout = getLayoutFor(child);
      const childLayout = requireChildLayout(parent, child);
      child.aspectRatio = aspectFor(child, childOwnLayout.aspect_ratio ?? child.baseAspectRatio ?? child.aspectRatio, 1.0);
      child.color = childOwnLayout.color || child.baseColor || child.color || DEFAULT_COLOR;
      const relPos = childLayout.rel_pos;
      const relWidth = Number(childLayout.rel_width);
      child.rect = {
        x: parent.rect.x + parent.rect.w * Number(relPos[0]),
        y: parent.rect.y + parent.rect.h * Number(relPos[1]),
        w: parent.rect.w * relWidth,
        h: parent.rect.w * relWidth * child.aspectRatio,
      };
      layoutChildren(child);
    }
  }

  layoutChildren(root);
  app.componentOrder.forEach(layoutPins);
  app.wireOrder.forEach(buildWirePaths);
  app.wiresByOwner.forEach(separateWireTracks);
  rebuildSpatialIndexes();
  app.geometryDirty = false;
}

function layoutPins(component) {
  const cr = contentRect(component);
  const pWidth = component.rect.w * component.boundaryRatio;
  const pinW = component.rect.w * component.pinSizeRatio;
  const pinH = pinW;
  const w2 = pinW / 2;
  const h2 = pinH / 2;

  function setupPin(pin, yCenter, isInput) {
    pin.rect = {
      x: (isInput ? component.rect.x : component.rect.x + component.rect.w) - pinW / 2,
      y: yCenter - pinH / 2,
      w: pinW,
      h: pinH,
    };
    pin.pos = { x: isInput ? component.rect.x : component.rect.x + component.rect.w, y: yCenter };
    pin.relPoints = [{ x: w2, y: 0 }, { x: -w2, y: -h2 }, { x: -w2, y: h2 }];

    if (isInput) {
      pin.outerStub = [{ x: component.rect.x - w2, y: yCenter }, { x: component.rect.x - pWidth, y: yCenter }];
      pin.innerStub = [{ x: component.rect.x + w2, y: yCenter }, { x: component.rect.x + pWidth, y: yCenter }];
    } else {
      pin.innerStub = [{ x: component.rect.x + component.rect.w - w2, y: yCenter }, { x: component.rect.x + component.rect.w - pWidth, y: yCenter }];
      pin.outerStub = [{ x: component.rect.x + component.rect.w + w2, y: yCenter }, { x: component.rect.x + component.rect.w + pWidth, y: yCenter }];
    }
  }

  if (component.inputPins.length) {
    const spacing = cr.h / (component.inputPins.length + 1);
    component.inputPins.forEach((pin, index) => setupPin(pin, cr.y + spacing * (index + 1), true));
  }

  if (component.outputPins.length) {
    const spacing = cr.h / (component.outputPins.length + 1);
    component.outputPins.forEach((pin, index) => setupPin(pin, cr.y + spacing * (index + 1), false));
  }
}

function activeStub(pin, isSource) {
  if (isSource) return pin.type === "input" ? pin.innerStub : pin.outerStub;
  return pin.type === "input" ? pin.outerStub : pin.innerStub;
}

function pinWireStrokeWorld(pin) {
  if (!pin || !pin.rect) return 0;
  return Math.max(0, Math.min(pin.rect.w, pin.rect.h) * WIRE_STROKE_PIN_RATIO);
}

function connectedWireStrokeWorld(source, sinks) {
  const endpointStrokes = [source, ...sinks].map(pinWireStrokeWorld).filter((width) => Number.isFinite(width));
  if (endpointStrokes.length === 0) return 0;
  return Math.min(...endpointStrokes);
}

function wireStrokePx(segment, hovered) {
  const strokeWorld = Number(segment.strokeWorld);
  const basePx = Math.max(0, Number.isFinite(strokeWorld) ? strokeWorld : 0) * app.camera.zoom;
  const scaledPx = hovered ? basePx * WIRE_HOVER_STROKE_MULTIPLIER : basePx;
  const maxPx = hovered ? WIRE_HOVER_STROKE_MAX_PX : WIRE_STROKE_MAX_PX;
  const cappedPx = Math.min(scaledPx, maxPx);
  return hovered ? Math.max(WIRE_HOVER_STROKE_MIN_PX, cappedPx) : cappedPx;
}

function buildWirePaths(wire) {
  wire.paths = [];
  wire.branches = [];
  wire.bbox = null;
  const source = wire.sourcePinId ? app.pins.get(wire.sourcePinId) : null;
  const sinks = wire.sinkPins.filter((sink) => sink && sink.rect);
  if (!source || sinks.length === 0) return;
  const strokeWorld = connectedWireStrokeWorld(source, sinks);

  const [srcPinPoint, srcBoundaryPoint] = activeStub(source, true);
  const sourceStub = [srcPinPoint, srcBoundaryPoint];
  wire.paths.push({ kind: "stub", points: sourceStub, bbox: pointsBBox(sourceStub), strokeWorld });
  wire.bbox = unionRect(wire.bbox, pointsBBox(sourceStub));

  for (const sink of sinks) {
    const [dstPinPoint, dstBoundaryPoint] = activeStub(sink, false);
    const sinkStub = [dstBoundaryPoint, dstPinPoint];
    const sinkBBox = pointsBBox(sinkStub);
    wire.paths.push({ kind: "stub", points: sinkStub, bbox: sinkBBox, strokeWorld });
    wire.bbox = unionRect(wire.bbox, sinkBBox);

    const owner = app.components.get(wire.ownerId);
    const route = wireGeometry.routeBetweenHorizontalStubs({
      sourcePinPoint: srcPinPoint,
      sourceBoundaryPoint: srcBoundaryPoint,
      sinkPinPoint: dstPinPoint,
      sinkBoundaryPoint: dstBoundaryPoint,
      bounds: owner ? contentRect(owner) : null,
    });
    const routeBBox = pointsBBox(route);
    wire.paths.push({ kind: "route", points: route, bbox: routeBBox, strokeWorld });
    wire.bbox = unionRect(wire.bbox, routeBBox);

    const branch = wireGeometry.dedupePath([...sourceStub, ...route.slice(1), ...sinkStub.slice(1)]);
    wire.branches.push({ points: branch, routePoints: route, bbox: pointsBBox(branch), strokeWorld });
  }
}

// Different signals that would bend on the same line get a track each.
function separateWireTracks(wires, ownerId) {
  const routes = [];
  for (const wire of wires) {
    (wire.branches || []).forEach((branch, index) => {
      routes.push({ wire: wire.id, wireObject: wire, index, points: branch.routePoints,
        spacing: branch.strokeWorld * WIRE_TRACK_STROKE_RATIO });
    });
  }
  const owner = app.components.get(ownerId);
  const boxes = (owner?.childIds || []).map((id) => app.components.get(id)?.rect).filter(Boolean);
  for (const [at, points] of wireGeometry.separateTracks(routes, boxes)) {
    const { wireObject: wire, index } = routes[at];
    const branch = wire.branches[index];
    // Beside the source stub, every branch has a sink stub and a route.
    const route = wire.paths[2 + 2 * index];
    route.points = points;
    route.bbox = pointsBBox(points);
    branch.points = wireGeometry.dedupePath([wire.paths[0].points[0], ...points, wire.paths[1 + 2 * index].points[1]]);
    branch.routePoints = points;
    branch.bbox = pointsBBox(branch.points);
  }
}

// The explorer tree is the planned fidelity: expanded means structural,
// collapsed means behavioral, and Apply & Run rebuilds to match. The canvas
// follows the plan at once for parts that exist: a part planned collapsed is
// drawn closed (its visual abstraction, such as a word gate's symbol or a
// device view, or a closed box) even before Apply. A part planned expanded
// but still built as one block stays a block until Apply builds its parts.
function hasChildren(component) {
  return (component?.childIds?.length ?? 0) > 0;
}

function plannedFidelity(component) {
  return app.explorer ? app.explorer.modeFor(component) : component?.fidelity;
}

// Built behavioral, and Apply & Run will build it from its parts.
function pendingStructural(component) {
  return component?.fidelity === "behavioral" && plannedFidelity(component) === "structural";
}

// Parts that exist only after Apply & Run are listed by a build-only preview
// of the draft (no simulation) and shown in gray in the explorer.
let previewRequest = 0;
let previewTimer = null;
function schedulePreview() {
  clearTimeout(previewTimer);
  previewTimer = setTimeout(() => refreshPreview().catch((error) => {
    console.warn("Preview unavailable", error);
    app.explorer?.setPreview(null);
  }), 150);
}

async function refreshPreview() {
  const request = ++previewRequest;
  const needed = [...app.components.values()].some(pendingStructural);
  if (!needed || !app.explorer?.profile.editable) {
    app.explorer?.setPreview(null);
    return;
  }
  const response = await visualizerRequest(apiUrl("api/circuit/preview"), {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({
      scenario: app.scenario,
      fidelity: app.profile?.fidelityPreset || scenarioFidelity(app.scenario),
      exactOverrides: { ...app.explorer.draftOverrides },
    }),
  });
  if (!response.ok) throw new Error(await response.text());
  const payload = await response.json();
  if (request === previewRequest) app.explorer.setPreview(payload.components);
}

// Something selected lies inside this part, so it must be open to show it.
// Its own boundary pins are drawn even when it is closed.
function selectionInside(component) {
  const selection = app.selection;
  if (!selection || !app.selectionPath.has(component.id)) return false;
  if (selection.type === "component") return selection.id !== component.id;
  if (selection.type === "pin") return app.pins.get(selection.id)?.componentId !== component.id;
  return true;
}

function deviceViewsEnabled() {
  return ui.deviceViews.getAttribute("aria-pressed") === "true";
}

// Existing canvas pictures, independent of the implementation being run.
function canvasAbstractionKind(component) {
  if (!component) return null;
  if (CircuitDeviceView.supports(component)) return "device";
  if (CircuitMemoryCellView.supports(component.type, "behavioral")) return "cell";
  if (component.visualAbstraction === "register" || /^Register<\d+>$/.test(component.type)) return "register";
  if (component.visualAbstraction === "register-file" || component.registerView || component.type === "RegisterFile32x32") return "register-file";
  if (component.visualAbstraction === "memory" || isMemoryArrayType(component.type)) return "memory";
  return basicLogicGateKind(component) ? "gate" : null;
}

function outermostAbstraction(component) {
  let outermost = null;
  for (let current = component; current; current = app.components.get(current.parentId)) {
    if (canvasAbstractionKind(current)) outermost = current;
  }
  return outermost;
}

function deviceViewComponent(component) {
  return deviceViewsEnabled() && Boolean(canvasAbstractionKind(component))
    && outermostAbstraction(component) === component;
}

async function toggleDeviceViews() {
  ui.deviceViews.setAttribute("aria-pressed", String(!deviceViewsEnabled()));
  app.hover = null;
  app.memoryScrollControls = [];
  tooltip.style.display = "none";
  // Selecting a hidden child keeps the camera/inspector on its visible owner.
  if (app.selection) setSelection(app.selection.type, app.selection.id);
  requestRender();
  if (app.sessionId) {
    await refreshComponentStates(app.currentIndex, app.stateRequestId);
    updateInspector();
  }
}

// Closed by the plan (or built as one block), independent of zoom.
function componentClosedByView(component) {
  if (deviceViewComponent(component)) return true;
  if (component?.fidelity === "behavioral") return true;
  return plannedFidelity(component) === "behavioral" && !selectionInside(component);
}

function componentOpen(component) {
  return hasChildren(component) && componentCanDescend(component) && !componentClosedByView(component);
}

// Drawn on the canvas: every enclosing part is open.
function componentDrawn(component) {
  for (let parent = app.components.get(component?.parentId); parent; parent = app.components.get(parent.parentId)) {
    if (!componentOpen(parent)) return false;
  }
  return Boolean(component);
}

function componentCanDescend(component) {
  if (!component || !component.rect) return false;
  const projectedWidth = Math.abs(
    component.rect.w * app.camera.zoom * app.dpr,
  );
  const configured=Number(app.settings.topology_detail_min_pixels??COMPONENT_DESCEND_MIN_DEVICE_PX);
  const minimum=Number.isFinite(configured)?Math.max(1,Math.min(64,configured)):COMPONENT_DESCEND_MIN_DEVICE_PX;
  return projectedWidth >= minimum
    || app.selectionPath.has(component.id);
}

function visibleGeometryComponents() {
  const root = app.components.get(app.rootId);
  if (!root || !root.rect) return [];
  const visible = [];
  const viewport = viewRect();

  const walk = (component) => {
    if (!component || !component.rect) return;
    if (
      !rectIntersects(component.rect, viewport)
      && !app.selectionPath.has(component.id)
    ) {
      return;
    }
    visible.push(component);
    if (!componentOpen(component)) return;
    for (const childId of component.childIds) {
      walk(app.components.get(childId));
    }
  };
  walk(root);
  return visible;
}

function rebuildSpatialIndexes() {
  app.componentIndex = new SpatialHash(260);
  app.pinIndex = new SpatialHash(180);
  app.wireIndex = new SpatialHash(260);

  // Index every part, pin and wire once, independent of the camera and of
  // what is open; hover and click accept only what is drawn at that moment
  // (componentDrawn and friends), so panning, zooming, opening and closing
  // need no rebuild. z is depth-first order: children above their parent.
  let z = 0;
  const walk = (component) => {
    if (!component) return;
    if (component.rect) app.componentIndex.insert({ id: component.id, z: z++ }, component.rect);
    for (const childId of component.childIds || []) walk(app.components.get(childId));
  };
  walk(app.components.get(app.rootId));
  app.pinOrder.forEach((pin, index) => {
    if (pin.rect) app.pinIndex.insert({ id: pin.id, z: index }, pin.rect);
  });
  app.wireOrder.forEach((wire, index) => {
    if (!wire.bbox) return;
    const padded = { x: wire.bbox.x - 8, y: wire.bbox.y - 8, w: wire.bbox.w + 16, h: wire.bbox.h + 16 };
    app.wireIndex.insert({ id: wire.id, z: index }, padded);
  });
}

function resizeCanvas() {
  const bounds = canvas.getBoundingClientRect();
  const nextWidth = Math.max(1, Math.round(bounds.width));
  const nextHeight = Math.max(1, Math.round(bounds.height));
  const nextDpr = Math.max(1, window.devicePixelRatio || 1);
  if (nextWidth === app.width && nextHeight === app.height && nextDpr === app.dpr) return;

  app.width = nextWidth;
  app.height = nextHeight;
  app.dpr = nextDpr;
  canvas.width = Math.floor(nextWidth * nextDpr);
  canvas.height = Math.floor(nextHeight * nextDpr);
  ctx.setTransform(nextDpr, 0, 0, nextDpr, 0, 0);
}

function currentGridSpacing() {
  const worldUnitsPerLine = GRID_TARGET_PIXELS / app.camera.zoom;
  if (!Number.isFinite(worldUnitsPerLine) || worldUnitsPerLine <= 0) return;
  let powerOfTen = 10 ** Math.floor(Math.log10(worldUnitsPerLine));
  let gridSpacing = powerOfTen;
  if (worldUnitsPerLine / powerOfTen < 0.5) gridSpacing = powerOfTen / 2;
  if (worldUnitsPerLine / powerOfTen > 2) gridSpacing = powerOfTen * 2;
  return Number.isFinite(gridSpacing) && gridSpacing > 0 ? gridSpacing : null;
}

function drawGridLines(worldRect, minorColor, majorColor, lineWidth = 1, clipWorldRect = null) {
  const step = currentGridSpacing();
  if (!step || !worldRect || worldRect.w <= 0 || worldRect.h <= 0) return;

  const xStart = Math.floor(worldRect.x / step) * step;
  const yStart = Math.floor(worldRect.y / step) * step;
  const xEnd = worldRect.x + worldRect.w + step;
  const yEnd = worldRect.y + worldRect.h + step;
  if (!Number.isFinite(xStart) || !Number.isFinite(yStart) || !Number.isFinite(xEnd) || !Number.isFinite(yEnd)) return;

  if (clipWorldRect) {
    const clipRect = clipScreenRect(rectToScreenRect(clipWorldRect), 0);
    if (!clipRect) return;
    ctx.save();
    ctx.beginPath();
    ctx.rect(clipRect.x, clipRect.y, clipRect.w, clipRect.h);
    ctx.clip();
  }

  ctx.lineWidth = lineWidth;
  ctx.lineCap = "butt";
  for (let x = xStart; x <= xEnd; x += step) {
    const start = worldToScreen({ x, y: worldRect.y });
    const end = worldToScreen({ x, y: worldRect.y + worldRect.h });
    const gridIndex = Math.round(x / step);
    ctx.strokeStyle = Math.abs(gridIndex % 10) === 0 ? majorColor : minorColor;
    ctx.lineWidth = Math.abs(gridIndex % 10) === 0 ? Math.max(1, lineWidth + 0.5) : lineWidth;
    ctx.beginPath();
    ctx.moveTo(start.x, start.y);
    ctx.lineTo(end.x, end.y);
    ctx.stroke();
  }

  for (let y = yStart; y <= yEnd; y += step) {
    const start = worldToScreen({ x: worldRect.x, y });
    const end = worldToScreen({ x: worldRect.x + worldRect.w, y });
    const gridIndex = Math.round(y / step);
    ctx.strokeStyle = Math.abs(gridIndex % 10) === 0 ? majorColor : minorColor;
    ctx.lineWidth = Math.abs(gridIndex % 10) === 0 ? Math.max(1, lineWidth + 0.5) : lineWidth;
    ctx.beginPath();
    ctx.moveTo(start.x, start.y);
    ctx.lineTo(end.x, end.y);
    ctx.stroke();
  }

  if (clipWorldRect) ctx.restore();
}

function drawGrid() {
  drawGridLines(viewRect(), GRID_BACKGROUND_MINOR, GRID_BACKGROUND_MAJOR);
}

function drawComponentGrid(component, vr) {
  const visibleRect = intersectRect(component.rect, vr);
  if (!visibleRect) return;
  const screenRect = rectToScreenRect(component.rect);
  if (Math.abs(screenRect.w) < GRID_COMPONENT_MIN_SCREEN_SIZE || Math.abs(screenRect.h) < GRID_COMPONENT_MIN_SCREEN_SIZE) return;
  drawGridLines(visibleRect, GRID_COMPONENT_MINOR, GRID_COMPONENT_MAJOR, 1, component.rect);
}

function strokePolyline(points, color, lineWidth) {
  if (points.length < 2 || lineWidth <= 0) return;
  const screenPoints = points.map(worldToScreen);
  const margin = Math.max(SCREEN_CLIP_MARGIN_PX, lineWidth * 2);
  ctx.strokeStyle = color;
  ctx.lineWidth = lineWidth;
  ctx.lineCap = "square";
  ctx.lineJoin = "miter";

  let hasVisibleSegment = false;
  ctx.beginPath();
  for (let i = 0; i < screenPoints.length - 1; i += 1) {
    const clipped = clipScreenLine(screenPoints[i], screenPoints[i + 1], margin);
    if (!clipped) continue;
    ctx.moveTo(clipped[0].x, clipped[0].y);
    ctx.lineTo(clipped[1].x, clipped[1].y);
    hasVisibleSegment = true;
  }
  if (hasVisibleSegment) ctx.stroke();
}

function strokeWirePolyline(points, color, lineWidth, highlighted) {
  if (highlighted) {
    const haloWidth = Math.max(WIRE_HIGHLIGHT_HALO_MIN_PX, lineWidth + WIRE_HIGHLIGHT_HALO_EXTRA_PX);
    strokePolyline(points, WIRE_HIGHLIGHT_HALO_COLOR, haloWidth);
  }
  strokePolyline(points, color, lineWidth);
}

function clipScreenLine(start, end, margin = SCREEN_CLIP_MARGIN_PX) {
  if (!Number.isFinite(start.x) || !Number.isFinite(start.y) || !Number.isFinite(end.x) || !Number.isFinite(end.y)) {
    return null;
  }

  const bounds = screenClipBounds(margin);
  const LEFT = 1;
  const RIGHT = 2;
  const TOP = 4;
  const BOTTOM = 8;

  function code(point) {
    let result = 0;
    if (point.x < bounds.minX) result |= LEFT;
    else if (point.x > bounds.maxX) result |= RIGHT;
    if (point.y < bounds.minY) result |= TOP;
    else if (point.y > bounds.maxY) result |= BOTTOM;
    return result;
  }

  let x0 = start.x;
  let y0 = start.y;
  let x1 = end.x;
  let y1 = end.y;
  let code0 = code({ x: x0, y: y0 });
  let code1 = code({ x: x1, y: y1 });

  while (true) {
    if ((code0 | code1) === 0) return [{ x: x0, y: y0 }, { x: x1, y: y1 }];
    if ((code0 & code1) !== 0) return null;

    const outside = code0 || code1;
    let x = 0;
    let y = 0;
    if (outside & TOP) {
      x = x0 + ((x1 - x0) * (bounds.minY - y0)) / (y1 - y0);
      y = bounds.minY;
    } else if (outside & BOTTOM) {
      x = x0 + ((x1 - x0) * (bounds.maxY - y0)) / (y1 - y0);
      y = bounds.maxY;
    } else if (outside & RIGHT) {
      y = y0 + ((y1 - y0) * (bounds.maxX - x0)) / (x1 - x0);
      x = bounds.maxX;
    } else if (outside & LEFT) {
      y = y0 + ((y1 - y0) * (bounds.minX - x0)) / (x1 - x0);
      x = bounds.minX;
    }

    if (!Number.isFinite(x) || !Number.isFinite(y)) return null;
    if (outside === code0) {
      x0 = x;
      y0 = y;
      code0 = code({ x: x0, y: y0 });
    } else {
      x1 = x;
      y1 = y;
      code1 = code({ x: x1, y: y1 });
    }
  }
}

function pointAtFraction(path, fraction) {
  if (!path.length) return { x: 0, y: 0 };
  const lengths = [];
  let total = 0;
  for (let i = 0; i < path.length - 1; i += 1) {
    const length = Math.hypot(path[i + 1].x - path[i].x, path[i + 1].y - path[i].y);
    lengths.push(length);
    total += length;
  }
  if (total <= 0) return { ...path[0] };
  const target = total * fraction;
  let traversed = 0;
  for (let i = 0; i < lengths.length; i += 1) {
    if (traversed + lengths[i] >= target) {
      const local = lengths[i] ? (target - traversed) / lengths[i] : 0;
      return {
        x: path[i].x + (path[i + 1].x - path[i].x) * local,
        y: path[i].y + (path[i + 1].y - path[i].y) * local,
      };
    }
    traversed += lengths[i];
  }
  return { ...path[path.length - 1] };
}

function pathLengthWorld(path) {
  let total = 0;
  for (let i = 0; i < path.length - 1; i += 1) {
    total += Math.hypot(path[i + 1].x - path[i].x, path[i + 1].y - path[i].y);
  }
  return total;
}

function busSlashLengthWorld(strokeWorld, routeLength) {
  const targetLength = Math.max(0, strokeWorld || 0) * BUS_SLASH_LENGTH_STROKE_RATIO;
  const routeCap = Math.max(0, routeLength || 0) * BUS_SLASH_MAX_ROUTE_RATIO;
  return routeCap > 0 ? Math.min(targetLength, routeCap) : 0;
}

function drawBusSlash(worldPoint, color, lineWidth, slashLength, highlighted) {
  if (slashLength <= 0) return;
  const half = slashLength / 2;
  strokeWirePolyline([
    { x: worldPoint.x - half, y: worldPoint.y + half },
    { x: worldPoint.x + half, y: worldPoint.y - half },
  ], color, lineWidth, highlighted);
}

function drawBusAnnotations(wire, path, color, lineWidth, strokeWorld, highlighted) {
  if (wire.width <= 1) return;
  const slashLength = busSlashLengthWorld(strokeWorld, pathLengthWorld(path));
  drawBusSlash(pointAtFraction(path, 0.33), color, lineWidth, slashLength, highlighted);
  drawBusSlash(pointAtFraction(path, 0.66), color, lineWidth, slashLength, highlighted);
}

function isHovered(type, id) {
  return app.hover && app.hover.type === type && app.hover.id === id;
}

function isSelectedComponent(id) {
  return app.selection && app.selection.type === "component" && app.selection.id === id;
}

function isSelectedPin(id) {
  return app.selection && app.selection.type === "pin" && app.selection.id === id;
}

function isSelectedWire(id) {
  return app.selection && app.selection.type === "wire" && app.selection.id === id;
}

function drawWire(wire, vr, forceHighlight = false) {
  if (!wire.paths || !wire.bbox) return;
  const color = `rgb(${valueColor(wireValue(wire)).join(",")})`;
  const highlighted = forceHighlight || isHovered("wire", wire.id) || isSelectedWire(wire.id);
  const wireCullMargin = (WIRE_HOVER_STROKE_MAX_PX + SCREEN_CLIP_MARGIN_PX) / app.camera.zoom;
  if (!rectIntersects(padRect(wire.bbox, wireCullMargin), vr)) return;
  const drawSegments = wire.branches && wire.branches.length ? wire.branches : wire.paths;
  for (const segment of drawSegments) {
    const lineWidth = wireStrokePx(segment, highlighted);
    const segmentCullMargin = (lineWidth / 2 + SCREEN_CLIP_MARGIN_PX) / app.camera.zoom;
    if (!rectIntersects(padRect(segment.bbox, segmentCullMargin), vr)) continue;
    strokeWirePolyline(segment.points, color, lineWidth, highlighted);
    if (segment.routePoints) drawBusAnnotations(wire, segment.routePoints, color, lineWidth, segment.strokeWorld, highlighted);
    else if (segment.kind === "route") drawBusAnnotations(wire, segment.points, color, lineWidth, segment.strokeWorld, highlighted);
  }
}

function drawOwnedWires(ownerId, vr) {
  const wires = app.wiresByOwner.get(ownerId) || [];
  for (const wire of wires) drawWire(wire, vr);
}

function drawWireOverlay(vr) {
  const overlayIds = new Set();
  if (app.hover && app.hover.type === "wire") overlayIds.add(app.hover.id);
  if (app.selection && app.selection.type === "wire") overlayIds.add(app.selection.id);
  for (const wireId of overlayIds) {
    const wire = app.wires.get(wireId);
    if (wire) drawWire(wire, vr, true);
  }
}

function drawRoundedRect(rect, fillStyle, strokeStyle, lineWidth) {
  const screenRect = rectToScreenRect(rect);
  const clipped = clipScreenRect(screenRect);
  if (!clipped) return;

  const canDrawDirectly = Math.abs(screenRect.w) <= MAX_DIRECT_CANVAS_SIZE_PX
    && Math.abs(screenRect.h) <= MAX_DIRECT_CANVAS_SIZE_PX
    && Math.abs(screenRect.x) <= MAX_DIRECT_CANVAS_SIZE_PX
    && Math.abs(screenRect.y) <= MAX_DIRECT_CANVAS_SIZE_PX;

  if (!canDrawDirectly) {
    if (fillStyle) {
      ctx.fillStyle = fillStyle;
      ctx.fillRect(clipped.x, clipped.y, clipped.w, clipped.h);
    }
    if (strokeStyle && lineWidth > 0) drawVisibleRectEdges(screenRect, strokeStyle, lineWidth);
    return;
  }

  const radius = Math.min(5, Math.abs(screenRect.w) / 2, Math.abs(screenRect.h) / 2);
  ctx.beginPath();
  if (ctx.roundRect) {
    ctx.roundRect(screenRect.x, screenRect.y, screenRect.w, screenRect.h, radius);
  } else {
    ctx.rect(screenRect.x, screenRect.y, screenRect.w, screenRect.h);
  }
  if (fillStyle) {
    ctx.fillStyle = fillStyle;
    ctx.fill();
  }
  if (strokeStyle && lineWidth > 0) {
    ctx.strokeStyle = strokeStyle;
    ctx.lineWidth = lineWidth;
    ctx.stroke();
  }
}

function drawVisibleRectEdges(screenRect, strokeStyle, lineWidth) {
  const bounds = screenClipBounds(SCREEN_CLIP_MARGIN_PX);
  const left = screenRect.x;
  const right = screenRect.x + screenRect.w;
  const top = screenRect.y;
  const bottom = screenRect.y + screenRect.h;
  ctx.strokeStyle = strokeStyle;
  ctx.lineWidth = lineWidth;
  ctx.beginPath();

  if (top >= bounds.minY && top <= bounds.maxY && right >= bounds.minX && left <= bounds.maxX) {
    ctx.moveTo(clamp(left, bounds.minX, bounds.maxX), top);
    ctx.lineTo(clamp(right, bounds.minX, bounds.maxX), top);
  }
  if (bottom >= bounds.minY && bottom <= bounds.maxY && right >= bounds.minX && left <= bounds.maxX) {
    ctx.moveTo(clamp(left, bounds.minX, bounds.maxX), bottom);
    ctx.lineTo(clamp(right, bounds.minX, bounds.maxX), bottom);
  }
  if (left >= bounds.minX && left <= bounds.maxX && bottom >= bounds.minY && top <= bounds.maxY) {
    ctx.moveTo(left, clamp(top, bounds.minY, bounds.maxY));
    ctx.lineTo(left, clamp(bottom, bounds.minY, bounds.maxY));
  }
  if (right >= bounds.minX && right <= bounds.maxX && bottom >= bounds.minY && top <= bounds.maxY) {
    ctx.moveTo(right, clamp(top, bounds.minY, bounds.maxY));
    ctx.lineTo(right, clamp(bottom, bounds.minY, bounds.maxY));
  }

  ctx.stroke();
}

function ellipsizeText(text, maxWidth) {
  if (!text || maxWidth <= 0) return "";
  if (ctx.measureText(text).width <= maxWidth) return text;

  const ellipsis = "...";
  if (ctx.measureText(ellipsis).width > maxWidth) return "";

  let left = 0;
  let right = text.length;
  while (left < right) {
    const mid = Math.ceil((left + right) / 2);
    if (ctx.measureText(`${text.slice(0, mid)}${ellipsis}`).width <= maxWidth) left = mid;
    else right = mid - 1;
  }
  return `${text.slice(0, left)}${ellipsis}`;
}

function clippedRectText(text, screenRect, fontSize, color, align = "center") {
  if (fontSize < 1 || screenRect.w <= TITLE_TEXT_PADDING_PX * 2 || screenRect.h <= 0) return;
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped) return;

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  ctx.font = `${Math.floor(fontSize)}px Arial, Helvetica, sans-serif`;
  const fitted = ellipsizeText(text, Math.max(0, screenRect.w - TITLE_TEXT_PADDING_PX * 2));
  if (fitted) {
    ctx.fillStyle = color;
    ctx.textAlign = align;
    ctx.textBaseline = "middle";
    let x = screenRect.x + screenRect.w / 2;
    if (align === "left") x = screenRect.x + TITLE_TEXT_PADDING_PX;
    if (align === "right") x = screenRect.x + screenRect.w - TITLE_TEXT_PADDING_PX;
    ctx.fillText(fitted, x, screenRect.y + screenRect.h / 2);
  }
  ctx.restore();
}

function polygonCentroid(points) {
  if (!points.length) return { x: 0, y: 0 };
  const total = points.reduce((sum, point) => ({ x: sum.x + point.x, y: sum.y + point.y }), { x: 0, y: 0 });
  return { x: total.x / points.length, y: total.y / points.length };
}

function contrastingTextColor(rgb) {
  const luminance = 0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2];
  return luminance > 150 ? "rgb(18, 24, 32)" : "rgb(245, 245, 245)";
}

function drawTextInsidePolygon(text, points, maxWidth, fontSize, color) {
  if (!text || points.length < 3 || maxWidth <= 0 || fontSize < PIN_LABEL_MIN_FONT_PX) return;
  ctx.save();
  ctx.font = `${Math.floor(fontSize)}px Arial, Helvetica, sans-serif`;
  const fitted = ellipsizeText(text, maxWidth);
  if (fitted) {
    ctx.beginPath();
    points.forEach((point, index) => {
      if (index === 0) ctx.moveTo(point.x, point.y);
      else ctx.lineTo(point.x, point.y);
    });
    ctx.closePath();
    ctx.clip();
    const center = polygonCentroid(points);
    ctx.fillStyle = color;
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    ctx.fillText(fitted, center.x, center.y);
  }
  ctx.restore();
}

function componentStrokeScale() {
  return Math.min(1, Math.sqrt(Math.max(0.0001, app.camera.zoom)));
}

function componentScreenSizeFactor(component) {
  if (!component || !component.rect) return 1;
  const screenRect = rectToScreenRect(component.rect);
  const size = Math.min(Math.abs(screenRect.w), Math.abs(screenRect.h));
  return clamp(
    (size - COMPONENT_STROKE_FADE_START_PX) / (COMPONENT_STROKE_FULL_SIZE_PX - COMPONENT_STROKE_FADE_START_PX),
    0,
    1,
  );
}

function componentStrokeStyle(component, selected, hovered) {
  if (selected) return "rgb(255, 193, 7)";
  if (hovered) return "rgba(238, 244, 255, 0.95)";
  const factor = componentScreenSizeFactor(component);
  if (factor <= 0) return null;
  const alpha = clamp(
    COMPONENT_STROKE_MIN_ALPHA + factor * componentStrokeScale() * (COMPONENT_STROKE_MAX_ALPHA - COMPONENT_STROKE_MIN_ALPHA),
    COMPONENT_STROKE_MIN_ALPHA,
    COMPONENT_STROKE_MAX_ALPHA,
  );
  return `rgba(238, 244, 255, ${alpha})`;
}

function componentStrokeWidth(component, selected, hovered) {
  const scale = componentStrokeScale();
  if (selected || hovered) {
    return clamp(COMPONENT_STROKE_ACTIVE_PX * scale, COMPONENT_STROKE_ACTIVE_MIN_PX, COMPONENT_STROKE_ACTIVE_PX);
  }
  const factor = componentScreenSizeFactor(component);
  if (factor <= 0) return 0;
  const weightedFactor = 0.35 + factor * 0.65;
  return Math.max(COMPONENT_STROKE_MIN_PX, COMPONENT_STROKE_BASE_PX * scale * weightedFactor);
}

function componentTitleSeparatorWidth(component, selected, hovered, strokeWidth) {
  if (!component || !component.rect || strokeWidth <= 0) return 0;
  const screenRect = rectToScreenRect(component.rect);
  const size = Math.min(Math.abs(screenRect.w), Math.abs(screenRect.h));
  const factor = selected || hovered
    ? clamp((size - COMPONENT_STROKE_FADE_START_PX) / (COMPONENT_TITLE_SEPARATOR_START_PX - COMPONENT_STROKE_FADE_START_PX), 0, 1)
    : clamp((size - COMPONENT_TITLE_SEPARATOR_START_PX) / (COMPONENT_STROKE_FULL_SIZE_PX - COMPONENT_TITLE_SEPARATOR_START_PX), 0, 1);
  return strokeWidth * factor * 0.75;
}

function drawWorldHorizontalLine(x1, x2, y, strokeStyle, lineWidth) {
  if (!strokeStyle || lineWidth <= 0) return;
  const start = worldToScreen({ x: x1, y });
  const end = worldToScreen({ x: x2, y });
  const bounds = screenClipBounds(SCREEN_CLIP_MARGIN_PX);
  if (start.y < bounds.minY || start.y > bounds.maxY) return;
  if (Math.max(start.x, end.x) < bounds.minX || Math.min(start.x, end.x) > bounds.maxX) return;
  ctx.strokeStyle = strokeStyle;
  ctx.lineWidth = lineWidth;
  ctx.beginPath();
  ctx.moveTo(clamp(start.x, bounds.minX, bounds.maxX), start.y);
  ctx.lineTo(clamp(end.x, bounds.minX, bounds.maxX), end.y);
  ctx.stroke();
}

function componentDrawParts(component) {
  const titleHeight = component.rect.w * component.titleBarRatio;
  const fullRect = { x: component.rect.x, y: component.rect.y, w: component.rect.w, h: component.rect.h };
  const titleRect = { x: component.rect.x, y: component.rect.y, w: component.rect.w, h: titleHeight };
  const bodyRect = { x: component.rect.x, y: component.rect.y + titleHeight, w: component.rect.w, h: Math.max(0, component.rect.h - titleHeight) };
  const baseColor = component.color || DEFAULT_COLOR;
  const hoverAlpha = Math.max(baseColor[3] ?? DEFAULT_COLOR[3], 220);
  const fillColor = isHovered("component", component.id) ? rgba([baseColor[0], baseColor[1], baseColor[2], hoverAlpha]) : rgba(baseColor);

  const selected = isSelectedComponent(component.id);
  const hovered = isHovered("component", component.id);
  const strokeStyle = componentStrokeStyle(component, selected, hovered);
  const strokeWidth = componentStrokeWidth(component, selected, hovered);
  return {
    fullRect,
    titleRect,
    bodyRect,
    baseColor,
    fillColor,
    titleFillColor: rgba(darken(baseColor, 20)),
    strokeStyle,
    strokeWidth,
    titleSeparatorWidth: componentTitleSeparatorWidth(component, selected, hovered, strokeWidth),
  };
}

const BASIC_LOGIC_GATE_VISUALS = {
  ANDGate: "and",
  NANDGate: "nand",
  ORGate: "or",
  NORGate: "nor",
  XORGate: "xor",
  NOTGate: "not",
};

// Word gates (ANDGate<32>, NOTGate<8>, ...) use the one-bit gate's symbol.
const WORD_GATE_TYPE = /^(AND|NAND|OR|NOR|XOR|NOT)Gate<(\d+)>$/;

function basicLogicGateKind(component) {
  const word = WORD_GATE_TYPE.exec(component?.type || "");
  return BASIC_LOGIC_GATE_VISUALS[component.type] || (word ? word[1].toLowerCase() : null);
}

function wordGateWidth(component) {
  const word = WORD_GATE_TYPE.exec(component?.type || "");
  return word ? Number(word[2]) : 0;
}

function drawWordGateWidth(component, parts, width) {
  const rect = rectToScreenRect(parts.bodyRect);
  if (rect.w < 28 || rect.h < 18) return;
  const size = clamp(Math.min(rect.w, rect.h) * 0.16, 8, 15);
  ctx.save();
  ctx.font = `600 ${size}px system-ui, sans-serif`;
  ctx.fillStyle = "rgba(238, 244, 255, 0.82)";
  ctx.textAlign = "right";
  ctx.textBaseline = "bottom";
  ctx.fillText(`/${width}`, rect.x + rect.w - size * 0.4, rect.y + rect.h - size * 0.25);
  ctx.restore();
}

function pinByName(pins, name) {
  return (pins || []).find((pin) => pin.name === name) || null;
}

function parseKnownBinary(value) {
  return typeof value === "string" && /^[01]+$/.test(value) ? Number.parseInt(value, 2) : null;
}

function registerWordDisplay(register) {
  if (!register) return "--";
  const bits = register.bits || "";
  const digits = Math.max(1, Math.ceil((bits.length || 32) / 4));
  if (register.hex) return register.hex.replace(/^0x/i, "").toUpperCase().padStart(digits, "0");
  if (!bits) return "--";
  if ([...bits].every((bit) => bit === "X")) return "X".repeat(digits);
  if ([...bits].every((bit) => bit === "Z")) return "Z".repeat(digits);
  return "MIXED";
}

function signalDisplay(value) {
  if (!value) return "X";
  if (/^[01]+$/.test(value)) {
    if (value.length <= 4) return value;
    const width = Math.max(1, Math.ceil(value.length / 4));
    return `0x${Number.parseInt(value, 2).toString(16).toUpperCase().padStart(width, "0")}`;
  }
  if ([...value].every((bit) => bit === "X")) return value.length <= 4 ? "X" : "UNKNOWN";
  if ([...value].every((bit) => bit === "Z")) return value.length <= 4 ? "Z" : "HIGH-Z";
  return "MIXED";
}

function constantSignalValue(component, outPin) {
  if (component.constantValue == null || !Number.isFinite(Number(component.constantValue))) {
    return outPin ? pinValue(outPin) : "X";
  }
  const width = Math.max(1, Math.min(64, Number(outPin && outPin.width ? outPin.width : 1)));
  let value = BigInt(Math.trunc(Number(component.constantValue)));
  const bits = [];
  for (let bit = width - 1; bit >= 0; bit -= 1) {
    bits.push(((value >> BigInt(bit)) & 1n) === 1n ? "1" : "0");
  }
  return bits.join("");
}

function drawScreenRoundedRect(rect, fillStyle, strokeStyle = null, lineWidth = 0, radius = 4) {
  ctx.beginPath();
  if (ctx.roundRect) ctx.roundRect(rect.x, rect.y, rect.w, rect.h, radius);
  else ctx.rect(rect.x, rect.y, rect.w, rect.h);
  if (fillStyle) {
    ctx.fillStyle = fillStyle;
    ctx.fill();
  }
  if (strokeStyle && lineWidth > 0) {
    ctx.strokeStyle = strokeStyle;
    ctx.lineWidth = lineWidth;
    ctx.stroke();
  }
}

function drawDefaultComponentBackground(parts) {
  drawRoundedRect(parts.bodyRect, parts.fillColor, null, 0);
  drawRoundedRect(parts.titleRect, parts.titleFillColor, null, 0);
}

function drawDefaultComponentForeground(component, parts) {
  drawRoundedRect(parts.fullRect, null, parts.strokeStyle, parts.strokeWidth);
  drawWorldHorizontalLine(
    parts.titleRect.x,
    parts.titleRect.x + parts.titleRect.w,
    parts.titleRect.y + parts.titleRect.h,
    parts.strokeStyle,
    parts.titleSeparatorWidth,
  );

  const titleScreenRect = rectToScreenRect(parts.titleRect);
  const fontSize = Math.min(
    component.rect.w * component.fontWidthRatio * app.camera.zoom,
    titleScreenRect.h * 0.68,
    MAX_COMPONENT_FONT_PX,
  );
  if (fontSize >= COMPONENT_TITLE_MIN_FONT_PX) {
    // ▸ marks a closed part with contents; a block that Apply & Run will
    // build from its parts says so.
    const closed = hasChildren(component) && !componentOpen(component);
    const title = pendingStructural(component) ? `${component.name} · Apply to build`
      : closed ? `▸ ${component.name}` : component.name;
    clippedRectText(title, titleScreenRect, fontSize, "rgb(240, 240, 240)");
  }
}

function drawScreenGatePath(fillStyle, strokeStyle, lineWidth, buildPath) {
  ctx.save();
  ctx.fillStyle = fillStyle;
  ctx.strokeStyle = strokeStyle;
  ctx.lineWidth = lineWidth;
  ctx.lineJoin = "round";
  ctx.lineCap = "round";
  ctx.beginPath();
  buildPath();
  ctx.fill();
  ctx.stroke();
  ctx.restore();
}

function drawGateTerminalLine(pin, from, to) {
  if (!pin || !from || !to) return;
  const strokeWorld = pinWireStrokeWorld(pin);
  const highlighted = isHovered("pin", pin.id) || isSelectedPin(pin.id);
  const lineWidth = wireStrokePx({ strokeWorld }, highlighted);
  const color = `rgb(${valueColor(pinValue(pin)).join(",")})`;
  strokeWirePolyline([from, to], color, lineWidth, highlighted);
}

function pinInnerContactPoint(pin) {
  return pin.innerStub && pin.innerStub.length ? pin.innerStub[0] : pin.pos;
}

function cubicBezierPoint(p0, p1, p2, p3, t) {
  const u = 1 - t;
  const uu = u * u;
  const tt = t * t;
  return {
    x: uu * u * p0.x + 3 * uu * t * p1.x + 3 * u * tt * p2.x + tt * t * p3.x,
    y: uu * u * p0.y + 3 * uu * t * p1.y + 3 * u * tt * p2.y + tt * t * p3.y,
  };
}

function cubicBezierXAtY(p0, p1, p2, p3, targetY) {
  const minY = Math.min(p0.y, p3.y);
  const maxY = Math.max(p0.y, p3.y);
  const clampedY = clamp(targetY, minY, maxY);
  const ascending = p3.y > p0.y;
  let lo = 0;
  let hi = 1;
  for (let i = 0; i < 28; i += 1) {
    const mid = (lo + hi) / 2;
    const point = cubicBezierPoint(p0, p1, p2, p3, mid);
    if (ascending ? point.y < clampedY : point.y > clampedY) lo = mid;
    else hi = mid;
  }
  return cubicBezierPoint(p0, p1, p2, p3, (lo + hi) / 2).x;
}

function drawLogicGateSymbol(component, parts, kind) {
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect);
  if (!clipped || screenRect.w < 16 || screenRect.h < 12) return;

  const padX = Math.max(3, Math.abs(screenRect.w) * 0.16);
  const padY = Math.max(3, Math.abs(screenRect.h) * 0.15);
  const innerLeft = screenRect.x + padX;
  const innerRight = screenRect.x + screenRect.w - padX;
  const aspectRatio = Number(component.aspectRatio);
  const symbolWidthScale = Number.isFinite(aspectRatio) && aspectRatio > 0 ? Math.min(1, aspectRatio) : 1;
  const innerWidth = Math.max(1, innerRight - innerLeft);
  const symbolWidth = Math.max(1, innerWidth * symbolWidthScale);
  const symbolCenterX = (innerLeft + innerRight) / 2;
  const left = symbolCenterX - symbolWidth / 2;
  const right = symbolCenterX + symbolWidth / 2;
  const top = screenRect.y + padY;
  const bottom = screenRect.y + screenRect.h - padY;
  const midY = (top + bottom) / 2;
  const width = Math.max(1, right - left);
  const height = Math.max(1, bottom - top);
  const bubbleRadius = clamp(Math.min(width, height) * 0.075, 2.5, 8);
  const strokeStyle = parts.strokeStyle || "rgba(238, 244, 255, 0.72)";
  const lineWidth = Math.max(1.25, parts.strokeWidth || 1.25);
  const symbolFill = "rgba(10, 18, 30, 0.92)";

  const inputPins = component.inputPins || [];
  const outputPins = component.outputPins || [];
  const symbolLayers = [];
  let inputEndpointX = () => left;
  let outputEndpointX = () => right;
  const pinScreenY = (pin) => worldToScreen(pin.pos).y;
  const terminalPoint = (x, pin) => screenToWorld({ x, y: pinScreenY(pin) });

  if (kind === "not") {
    const triRight = right - bubbleRadius * 2.4;
    inputEndpointX = () => left;
    outputEndpointX = () => triRight + bubbleRadius * 2;
    symbolLayers.push(() => {
      drawScreenGatePath(symbolFill, strokeStyle, lineWidth, () => {
        ctx.moveTo(left, top);
        ctx.lineTo(left, bottom);
        ctx.lineTo(triRight, midY);
        ctx.closePath();
      });
    });
    symbolLayers.push(() => {
      ctx.save();
      ctx.strokeStyle = strokeStyle;
      ctx.lineWidth = lineWidth;
      ctx.beginPath();
      ctx.arc(triRight + bubbleRadius, midY, bubbleRadius, 0, Math.PI * 2);
      ctx.stroke();
      ctx.restore();
    });
  } else {
    const hasBubble = kind === "nand" || kind === "nor";
    const shapeRight = hasBubble ? right - bubbleRadius * 2.4 : right;
    const gateKind = kind === "nand" ? "and" : kind === "nor" ? "or" : kind;
    let bubbleCenterX = shapeRight + bubbleRadius;

    if (gateKind === "and") {
      const shoulder = left + width * 0.42;
      const roundEndCenterX = shoulder * 0.25 + shapeRight * 0.75;
      symbolLayers.push(() => {
        drawScreenGatePath(symbolFill, strokeStyle, lineWidth, () => {
          ctx.moveTo(left, top);
          ctx.lineTo(shoulder, top);
          ctx.bezierCurveTo(shapeRight, top, shapeRight, bottom, shoulder, bottom);
          ctx.lineTo(left, bottom);
          ctx.closePath();
        });
      });
      inputEndpointX = () => left;
      outputEndpointX = () => roundEndCenterX;
      bubbleCenterX = roundEndCenterX + bubbleRadius;
    } else if (gateKind === "or" || gateKind === "xor") {
      const inputTerminalX = left + width * 0.18;
      const inputCurve = [
        { x: inputTerminalX, y: bottom },
        { x: left + width * 0.42, y: bottom - height * 0.26 },
        { x: left + width * 0.42, y: top + height * 0.26 },
        { x: inputTerminalX, y: top },
      ];
      symbolLayers.push(() => {
        drawScreenGatePath(symbolFill, strokeStyle, lineWidth, () => {
          ctx.moveTo(inputTerminalX, top);
          ctx.bezierCurveTo(left + width * 0.72, top, shapeRight, top + height * 0.12, shapeRight, midY);
          ctx.bezierCurveTo(shapeRight, bottom - height * 0.12, left + width * 0.72, bottom, inputTerminalX, bottom);
          ctx.bezierCurveTo(inputCurve[1].x, inputCurve[1].y, inputCurve[2].x, inputCurve[2].y, inputCurve[3].x, inputCurve[3].y);
          ctx.closePath();
        });
      });
      if (gateKind === "xor") {
        const xorCurve = [
          { x: left, y: bottom - height * 0.04 },
          { x: left + width * 0.28, y: bottom - height * 0.29 },
          { x: left + width * 0.28, y: top + height * 0.29 },
          { x: left, y: top + height * 0.04 },
        ];
        inputEndpointX = (pin) => cubicBezierXAtY(xorCurve[0], xorCurve[1], xorCurve[2], xorCurve[3], pinScreenY(pin));
        symbolLayers.push(() => {
          ctx.save();
          ctx.strokeStyle = strokeStyle;
          ctx.lineWidth = lineWidth * 0.85;
          ctx.lineCap = "round";
          ctx.beginPath();
          ctx.moveTo(xorCurve[0].x, xorCurve[0].y);
          ctx.bezierCurveTo(xorCurve[1].x, xorCurve[1].y, xorCurve[2].x, xorCurve[2].y, xorCurve[3].x, xorCurve[3].y);
          ctx.stroke();
          ctx.restore();
        });
      } else {
        inputEndpointX = (pin) => cubicBezierXAtY(inputCurve[0], inputCurve[1], inputCurve[2], inputCurve[3], pinScreenY(pin));
      }
      outputEndpointX = () => shapeRight;
    }

    if (hasBubble) {
      symbolLayers.push(() => {
        ctx.save();
        ctx.strokeStyle = strokeStyle;
        ctx.lineWidth = lineWidth;
        ctx.beginPath();
        ctx.arc(bubbleCenterX, midY, bubbleRadius, 0, Math.PI * 2);
        ctx.stroke();
        ctx.restore();
      });
    }
    if (hasBubble) outputEndpointX = () => bubbleCenterX + bubbleRadius;
  }

  for (const pin of inputPins) {
    if (!pin.pos) continue;
    drawGateTerminalLine(
      pin,
      pinInnerContactPoint(pin),
      terminalPoint(inputEndpointX(pin), pin),
    );
  }
  for (const pin of outputPins) {
    if (!pin.pos) continue;
    drawGateTerminalLine(
      pin,
      terminalPoint(outputEndpointX(pin), pin),
      pinInnerContactPoint(pin),
    );
  }
  for (const drawSymbolLayer of symbolLayers) drawSymbolLayer();
}

function adapterPinSignal(pin) {
  return pin ? pinValue(pin) : "X";
}

function signalBitAt(value, bitIndex) {
  if (!value || bitIndex == null || bitIndex < 0) return "X";
  if (value.length === 1) return bitIndex === 0 ? value[0] : "X";
  const charIndex = value.length - 1 - bitIndex;
  return charIndex >= 0 && charIndex < value.length ? value[charIndex] : "X";
}

function indexedPinNumber(pin, prefix) {
  const match = new RegExp(`^${prefix}_(\\d+)$`).exec(pin.name || "");
  return match ? Number.parseInt(match[1], 10) : null;
}

function sortedIndexedPins(pins, prefix) {
  return [...(pins || [])]
    .map((pin) => ({ pin, index: indexedPinNumber(pin, prefix) }))
    .filter((entry) => Number.isFinite(entry.index))
    .sort((a, b) => a.index - b.index)
    .map((entry) => entry.pin);
}

function pinMapByName(pins) {
  const result = new Map();
  (pins || []).forEach((pin) => result.set(pin.name, pin));
  return result;
}

function adapterStrokeWorld(component, pins) {
  const pinStrokes = (pins || [])
    .map(pinWireStrokeWorld)
    .filter((stroke) => Number.isFinite(stroke) && stroke > 0);
  if (pinStrokes.length) return Math.max(Math.min(...pinStrokes), Math.min(component.rect.w, component.rect.h) * 0.006);
  return Math.min(component.rect.w, component.rect.h) * 0.012;
}

function adapterPinsHighlighted(pins) {
  return (pins || []).some((pin) => pin && (isHovered("pin", pin.id) || isSelectedPin(pin.id)));
}

function drawAdapterPolyline(component, path, value, pins, width = 1, annotateBus = true) {
  if (!path || path.length < 2) return;
  const strokeWorld = adapterStrokeWorld(component, pins);
  const highlighted = adapterPinsHighlighted(pins);
  const lineWidth = Math.max(1, wireStrokePx({ strokeWorld }, highlighted));
  const color = `rgb(${valueColor(value).join(",")})`;
  strokeWirePolyline(path, color, lineWidth, highlighted);
  if (annotateBus && width > 1) {
    drawBusAnnotations({ width }, path, color, lineWidth, strokeWorld, highlighted);
  }
}

function drawAdapterJunction(component, point, value, pins) {
  const screen = worldToScreen(point);
  if (!Number.isFinite(screen.x) || !Number.isFinite(screen.y)) return;
  const radius = Math.max(1.6, Math.min(4.5, adapterStrokeWorld(component, pins) * app.camera.zoom * 0.9));
  ctx.beginPath();
  ctx.arc(screen.x, screen.y, radius, 0, Math.PI * 2);
  ctx.fillStyle = `rgb(${valueColor(value).join(",")})`;
  ctx.fill();
}

function drawAdapterPanel(worldRect, strokeStyle) {
  const screenRect = rectToScreenRect(worldRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 3 || screenRect.h < 3) return;
  drawScreenRoundedRect(
    screenRect,
    "rgba(8, 12, 18, 0.32)",
    strokeStyle || "rgba(238, 244, 255, 0.16)",
    Math.max(0.6, Math.min(1.4, Math.min(screenRect.w, screenRect.h) * 0.015)),
    Math.max(2, Math.min(5, Math.min(screenRect.w, screenRect.h) * 0.06)),
  );
}

function withComponentBodyClip(parts, minWidth, minHeight, draw) {
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < minWidth || screenRect.h < minHeight) return;
  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  draw(screenRect);
  ctx.restore();
}

function drawBitSplitterContents(component, parts) {
  const inputPin = pinByName(component.inputPins, "IN") || component.inputPins[0];
  const outputPins = sortedIndexedPins(component.outputPins, "OUT");
  if (!inputPin || !outputPins.length) return;

  withComponentBodyClip(parts, 34, 24, () => {
    const body = parts.bodyRect;
    const spineX = body.x + body.w * 0.47;
    const inputValue = adapterPinSignal(inputPin);
    const inputY = inputPin.pos.y;
    const laneYs = outputPins.map((pin) => pin.pos.y);
    const topY = Math.min(inputY, ...laneYs);
    const bottomY = Math.max(inputY, ...laneYs);
    const panelPad = Math.min(body.w, body.h) * 0.035;

    drawAdapterPanel(
      {
        x: spineX - panelPad * 1.4,
        y: topY - panelPad * 1.2,
        w: panelPad * 2.8,
        h: Math.max(panelPad * 2.4, bottomY - topY + panelPad * 2.4),
      },
      "rgba(124, 197, 255, 0.22)",
    );

    drawAdapterPolyline(
      component,
      [pinInnerContactPoint(inputPin), { x: spineX, y: inputY }],
      inputValue,
      [inputPin],
      inputPin.width || 1,
    );
    if (outputPins.length > 1 || Math.abs(bottomY - topY) > 0.001) {
      drawAdapterPolyline(component, [{ x: spineX, y: topY }, { x: spineX, y: bottomY }], inputValue, [inputPin], inputPin.width || outputPins.length);
    }
    drawAdapterJunction(component, { x: spineX, y: inputY }, inputValue, [inputPin]);

    outputPins.forEach((pin) => {
      const index = indexedPinNumber(pin, "OUT");
      const laneValue = adapterPinSignal(pin) || signalBitAt(inputValue, index);
      const junction = { x: spineX, y: pin.pos.y };
      drawAdapterPolyline(component, [junction, pinInnerContactPoint(pin)], laneValue, [pin], 1);
      drawAdapterJunction(component, junction, laneValue, [pin]);
    });
  });
}

function drawBitJoinerContents(component, parts) {
  const inputPins = sortedIndexedPins(component.inputPins, "IN");
  const outputPin = pinByName(component.outputPins, "OUT") || component.outputPins[0];
  if (!inputPins.length || !outputPin) return;

  withComponentBodyClip(parts, 34, 24, () => {
    const body = parts.bodyRect;
    const spineX = body.x + body.w * 0.53;
    const outputValue = adapterPinSignal(outputPin);
    const outputY = outputPin.pos.y;
    const laneYs = inputPins.map((pin) => pin.pos.y);
    const topY = Math.min(outputY, ...laneYs);
    const bottomY = Math.max(outputY, ...laneYs);
    const panelPad = Math.min(body.w, body.h) * 0.035;

    drawAdapterPanel(
      {
        x: spineX - panelPad * 1.4,
        y: topY - panelPad * 1.2,
        w: panelPad * 2.8,
        h: Math.max(panelPad * 2.4, bottomY - topY + panelPad * 2.4),
      },
      "rgba(124, 197, 255, 0.22)",
    );

    inputPins.forEach((pin) => {
      const laneValue = adapterPinSignal(pin);
      const junction = { x: spineX, y: pin.pos.y };
      drawAdapterPolyline(component, [pinInnerContactPoint(pin), junction], laneValue, [pin], 1);
      drawAdapterJunction(component, junction, laneValue, [pin]);
    });
    if (inputPins.length > 1 || Math.abs(bottomY - topY) > 0.001) {
      drawAdapterPolyline(component, [{ x: spineX, y: topY }, { x: spineX, y: bottomY }], outputValue, [outputPin], outputPin.width || inputPins.length);
    }
    drawAdapterPolyline(
      component,
      [{ x: spineX, y: outputY }, pinInnerContactPoint(outputPin)],
      outputValue,
      [outputPin],
      outputPin.width || 1,
    );
    drawAdapterJunction(component, { x: spineX, y: outputY }, outputValue, [outputPin]);
  });
}

function rewireRouteValue(sourcePin, mappings) {
  const sourceValue = adapterPinSignal(sourcePin);
  if (!mappings || mappings.length === 0) return sourceValue;
  return [...mappings]
    .sort((a, b) => {
      if (a.dstBit !== b.dstBit) return a.dstBit - b.dstBit;
      return a.srcBit - b.srcBit;
    })
    .map((mapping) => signalBitAt(sourceValue, mapping.srcBit))
    .join("");
}

function groupedRewireMappings(component) {
  const mappings = component.rewire && Array.isArray(component.rewire.mappings) ? component.rewire.mappings : [];
  if (!mappings.length) {
    const inputs = component.inputPins || [];
    const outputs = component.outputPins || [];
    const count = Math.min(inputs.length, outputs.length);
    return Array.from({ length: count }, (_, index) => ({
      srcWire: inputs[index].name,
      dstWire: outputs[index].name,
      mappings: [],
    }));
  }

  const groups = new Map();
  mappings.forEach((mapping) => {
    const key = `${mapping.srcWire}\u0000${mapping.dstWire}`;
    if (!groups.has(key)) {
      groups.set(key, { srcWire: mapping.srcWire, dstWire: mapping.dstWire, mappings: [] });
    }
    groups.get(key).mappings.push(mapping);
  });
  return [...groups.values()].sort((a, b) => {
    if (a.srcWire !== b.srcWire) return a.srcWire.localeCompare(b.srcWire);
    return a.dstWire.localeCompare(b.dstWire);
  });
}

function drawPackedRewireContents(component, parts, groups, model) {
  withComponentBodyClip(parts, 54, 40, () => {
    const body = parts.bodyRect;
    const outputPin = groups[0].outputPin;
    const packLeftX = body.x + body.w * 0.50;
    const packRightX = body.x + body.w * 0.76;
    const sourceYs = groups.map((group) => group.sourcePin.pos.y);
    const topY = Math.min(...sourceYs);
    const bottomY = Math.max(...sourceYs);
    const panelPad = Math.min(body.w, body.h) * 0.035;

    drawAdapterPanel(
      {
        x: packLeftX - panelPad,
        y: topY - panelPad * 1.2,
        w: packRightX - packLeftX + panelPad * 2,
        h: Math.max(panelPad * 2.4, bottomY - topY + panelPad * 2.4),
      },
      "rgba(148, 163, 184, 0.34)",
    );

    const modelGroups = new Map(
      model.groups.map((group) => [`${group.srcWire}\u0000${group.dstWire}`, group]),
    );
    const sortedYs = sourceYs.slice().sort((left, right) => left - right);
    const rowGapWorld = sortedYs.length > 1
      ? Math.min(...sortedYs.slice(1).map((y, index) => y - sortedYs[index]))
      : body.h;
    const labelFont = Math.max(7, Math.min(11, rowGapWorld * app.camera.zoom * 0.42));
    const labelWidth = Math.max(0, (packRightX - packLeftX) * app.camera.zoom - 6);

    groups.forEach((group) => {
      const value = rewireRouteValue(group.sourcePin, group.mappings);
      const contact = pinInnerContactPoint(group.sourcePin);
      const junction = { x: packLeftX, y: group.sourcePin.pos.y };
      drawAdapterPolyline(
        component,
        [contact, junction],
        value,
        [group.sourcePin],
        group.mappings.length || group.sourcePin.width || 1,
        false,
      );
      drawAdapterJunction(component, junction, value, [group.sourcePin]);

      const modeled = modelGroups.get(`${group.srcWire}\u0000${group.dstWire}`);
      const label = modeled && modeled.range ? modeled.range.label : "";
      if (label && labelWidth >= 16 && labelFont >= 7) {
        const center = worldToScreen({
          x: (packLeftX + packRightX) / 2,
          y: group.sourcePin.pos.y,
        });
        ctx.save();
        ctx.font = `700 ${Math.floor(labelFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
        ctx.textAlign = "center";
        ctx.textBaseline = "middle";
        ctx.fillStyle = "rgba(238, 244, 255, 0.76)";
        const fitted = ellipsizeText(label, labelWidth);
        if (fitted) ctx.fillText(fitted, center.x, center.y);
        ctx.restore();
      }
    });

    const outputValue = adapterPinSignal(outputPin);
    const outputJunction = { x: packRightX, y: outputPin.pos.y };
    drawAdapterPolyline(
      component,
      [outputJunction, pinInnerContactPoint(outputPin)],
      outputValue,
      [outputPin],
      outputPin.width || model.width,
    );
    drawAdapterJunction(component, outputJunction, outputValue, [outputPin]);
  });
}

function drawUnpackedRewireContents(component, parts, model, laneIndex = 0, laneCount = 1) {
  const source = pinByName(component.inputPins, model.source);
  const outputs = pinMapByName(component.outputPins);
  const taps = model.taps.map(tap => ({ ...tap, pin: outputs.get(tap.destination) }));
  if (!source || taps.some(tap => !tap.pin)) return;

  withComponentBodyClip(parts, 38, 24, () => {
    const body = parts.bodyRect;
    const fields = taps.some(tap => tap.width > 1);
    const multiple = laneCount > 1;
    const spineX = body.x + body.w * (multiple ? .18 + .18 * laneIndex / (laneCount - 1) : fields ? 0.28 : 0.42);
    const tapX = body.x + body.w * (multiple ? .48 : fields ? 0.40 : 0.54);
    const ys = taps.map(tap => tap.pin.pos.y).sort((a, b) => a - b);
    const allYs = (multiple ? component.outputPins.map(pin => pin.pos.y) : ys).slice().sort((a,b) => a-b);
    const rowGap = Math.min(body.h, ...allYs.slice(1).map((y, i) => y - allYs[i]));
    const tapRise = Math.min(rowGap * 0.22, body.h * 0.025);
    const topY = Math.min(source.pos.y, ys[0] - tapRise);
    const bottomY = Math.max(source.pos.y, ys[ys.length - 1]);
    const pad = Math.min(body.w, body.h) * 0.035;
    const busValue = adapterPinSignal(source);

    drawAdapterPanel({ x: spineX - pad, y: topY - pad,
      w: pad * 2, h: bottomY - topY + pad * 2 }, "rgba(148, 163, 184, 0.34)");
    drawAdapterPolyline(component, [pinInnerContactPoint(source), { x: spineX, y: source.pos.y }],
      busValue, [source], model.width);
    // One full-width source spine, independent of the number/width of fields.
    drawAdapterPolyline(component, [{ x: spineX, y: topY }, { x: spineX, y: bottomY }],
      busValue, [source], model.width, false);

    const fontPx = Math.min(12, rowGap * app.camera.zoom * (multiple ? .46 : .28));
    taps.forEach(tap => {
      const y = tap.pin.pos.y;
      const value = tap.sourceBits
        ? window.CircuitRewireGeometry.fieldValue(tap, busValue, model.unmappedDefault)
        : signalBitAt(busValue, tap.sourceBit);
      // Angled, labeled bus taps distinguish bit extraction from an ordinary
      // electrical junction. Do not put misleading junction dots on the spine.
      const path = [{ x: tapX, y }, pinInnerContactPoint(tap.pin)];
      if (!tap.sourceBits || tap.sourceBits.some(bit => bit !== null)) {
        path.unshift({ x: spineX, y: y - tapRise });
      }
      drawAdapterPolyline(component, path, value, [source, tap.pin], tap.width || 1, !fields);
      const availablePx = (pinInnerContactPoint(tap.pin).x - tapX) * app.camera.zoom - 8;
      if (fontPx >= 7 && availablePx >= 20) {
        const label = worldToScreen({ x: tapX + body.w * 0.025, y });
        ctx.save();
        ctx.font = `700 ${Math.floor(fontPx)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
        ctx.textAlign = "left";
        ctx.textBaseline = "bottom";
        ctx.fillStyle = "rgba(238, 244, 255, 0.88)";
        if (fields) {
          // Output width/name and the exact bit expression replace repeated
          // slash markers. Wrap at concatenation boundaries above each tap.
          const lines = [];
          let line = "";
          for (const word of tap.label.split(" ")) {
            const candidate = line ? `${line} ${word}` : word;
            if (line && ctx.measureText(candidate).width > availablePx) {
              lines.push(line); line = word;
            } else line = candidate;
          }
          if (line) lines.push(line);
          const lineHeight = Math.ceil(fontPx) + 2;
          const maxLines = Math.max(1, Math.floor(rowGap * app.camera.zoom * 0.75 / lineHeight) - 1);
          const visible = lines.slice(0, maxLines);
          if (lines.length > maxLines) visible[visible.length - 1] += " …";
          const texts = [`${tap.destination}[${tap.width}]`, ...visible];
          texts.forEach((text, index) => {
            const fitted = ellipsizeText(text, availablePx);
            if (fitted) ctx.fillText(fitted, label.x, label.y - 3 - (texts.length - 1 - index) * lineHeight);
          });
        } else {
          const fitted = ellipsizeText(tap.label, availablePx);
          if (fitted) ctx.fillText(fitted, label.x, label.y - 3);
        }
        ctx.restore();
      }
    });
  });
}

function drawRewireContents(component, parts) {
  const multiBusModel = window.CircuitRewireGeometry?.multiBusUnpackModel(component.rewire);
  if (multiBusModel) {
    multiBusModel.sources.forEach((source, i) =>
      drawUnpackedRewireContents(component, parts, source, i, multiBusModel.sources.length));
    return;
  }
  const unpackedModel = window.CircuitRewireGeometry?.unpackedBusModel(component.rewire)
    || window.CircuitRewireGeometry?.fieldExtractionModel(component.rewire);
  if (unpackedModel) {
    drawUnpackedRewireContents(component, parts, unpackedModel);
    return;
  }
  const inputPins = pinMapByName(component.inputPins);
  const outputPins = pinMapByName(component.outputPins);
  const groups = groupedRewireMappings(component)
    .map((group) => ({
      ...group,
      sourcePin: inputPins.get(group.srcWire),
      outputPin: outputPins.get(group.dstWire),
    }))
    .filter((group) => group.sourcePin && group.outputPin);
  if (!groups.length) return;

  const packedModel = window.CircuitRewireGeometry
    ? window.CircuitRewireGeometry.packedBusModel(component.rewire)
    : null;
  if (packedModel) {
    drawPackedRewireContents(component, parts, groups, packedModel);
    return;
  }

  withComponentBodyClip(parts, 38, 24, () => {
    const body = parts.bodyRect;
    const leftX = body.x + body.w * 0.42;
    const rightX = body.x + body.w * 0.58;
    const allYs = groups.flatMap((group) => [group.sourcePin.pos.y, group.outputPin.pos.y]);
    const topY = Math.min(...allYs);
    const bottomY = Math.max(...allYs);
    const panelPad = Math.min(body.w, body.h) * 0.04;

    drawAdapterPanel(
      {
        x: leftX - panelPad,
        y: topY - panelPad * 1.2,
        w: Math.max(panelPad * 2, rightX - leftX + panelPad * 2),
        h: Math.max(panelPad * 2.4, bottomY - topY + panelPad * 2.4),
      },
      "rgba(255, 184, 77, 0.24)",
    );

    const sourcePins = new Map();
    const outputPinsByName = new Map();
    groups.forEach((group) => {
      sourcePins.set(group.sourcePin.name, group.sourcePin);
      outputPinsByName.set(group.outputPin.name, group.outputPin);
    });

    sourcePins.forEach((pin) => {
      const value = adapterPinSignal(pin);
      const junction = { x: leftX, y: pin.pos.y };
      drawAdapterPolyline(component, [pinInnerContactPoint(pin), junction], value, [pin], pin.width || 1);
      drawAdapterJunction(component, junction, value, [pin]);
    });

    groups.forEach((group, index) => {
      const sourceY = group.sourcePin.pos.y;
      const outputY = group.outputPin.pos.y;
      const bendX = leftX + (rightX - leftX) * (index + 1) / (groups.length + 1);
      const route = [
        { x: leftX, y: sourceY },
        { x: bendX, y: sourceY },
        { x: bendX, y: outputY },
        { x: rightX, y: outputY },
      ];
      const value = rewireRouteValue(group.sourcePin, group.mappings);
      const routeWidth = group.mappings.length || Math.min(group.sourcePin.width || 1, group.outputPin.width || 1);
      drawAdapterPolyline(component, route, value, [group.sourcePin, group.outputPin], routeWidth);
      drawAdapterJunction(component, { x: bendX, y: outputY }, value, [group.outputPin]);
    });

    outputPinsByName.forEach((pin) => {
      const value = adapterPinSignal(pin);
      const junction = { x: rightX, y: pin.pos.y };
      drawAdapterPolyline(component, [junction, pinInnerContactPoint(pin)], value, [pin], pin.width || 1);
      drawAdapterJunction(component, junction, value, [pin]);
    });
  });
}

function drawMemoryCellValue(component, parts) {
  const fidelity = deviceViewComponent(component) ? "behavioral" : component.fidelity;
  if (!CircuitMemoryCellView.supports(component.type, fidelity)) return;
  const pins = Object.fromEntries([...component.inputPins, ...component.outputPins]
    .map(pin => [pin.name, pinValue(pin)]));
  const model = CircuitMemoryCellView.model(component.type, fidelity, pins);
  if (!model) return;
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (
    !clipped
    || screenRect.w < 120
    || screenRect.h < 84
  ) {
    return;
  }

  const panelWidth = screenRect.w * (model.fields.length > 1 ? 0.31 : 0.46);
  const panelHeight = screenRect.h * 0.5;
  if (panelWidth < 72 || panelHeight < 52) return;

  const gap = screenRect.w * 0.04;
  const groupWidth = model.fields.length * panelWidth + (model.fields.length - 1) * gap;
  const panel = {
    x: screenRect.x + (screenRect.w - groupWidth) / 2,
    y: screenRect.y + (screenRect.h - panelHeight) / 2 - (model.controls.length ? panelHeight * 0.08 : 0),
    w: panelWidth,
    h: panelHeight,
  };
  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  const longestLabel = Math.max(...model.fields.map(field => field.label.length));
  const labelSize = Math.max(8, Math.floor(Math.min(panelHeight * 0.13, panelWidth * 0.82 / (longestLabel * 0.64))));
  for (const field of model.fields) {
    const color = valueColor(field.value);
    drawScreenRoundedRect(
      panel,
      `rgba(${color.join(",")}, 0.12)`,
      `rgb(${color.join(",")})`,
      Math.max(1.5, Math.min(panelWidth, panelHeight) * 0.012),
      Math.min(panelWidth, panelHeight) * 0.07,
    );
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    ctx.font = `700 ${labelSize}px Arial, Helvetica, sans-serif`;
    ctx.fillStyle = "rgba(238, 244, 255, 0.72)";
    ctx.fillText(
      field.label,
      panel.x + panel.w / 2,
      panel.y + panel.h * 0.24,
    );
    ctx.font = `800 ${Math.floor(
      Math.min(panelHeight * 0.52, panelWidth * 0.28)
    )}px ui-monospace, SFMono-Regular, Consolas, monospace`;
    ctx.fillStyle = `rgb(${color.join(",")})`;
    ctx.fillText(
      field.value,
      panel.x + panel.w / 2,
      panel.y + panel.h * 0.65,
    );
    panel.x += panelWidth + gap;
  }
  if (model.controls.length) {
    ctx.font = `600 ${Math.max(8, Math.floor(Math.min(panelHeight * 0.12, screenRect.w / 29)))}px ui-monospace, monospace`;
    ctx.fillStyle = "rgba(238, 244, 255, 0.82)";
    ctx.fillText(model.controls.map(control => `${control.pin}=${control.value}`).join("  "),
      screenRect.x + screenRect.w / 2, panel.y + panel.h * 1.2);
  }
  ctx.restore();
}

function drawRegisterValue(component, parts) {
  const qPin = pinByName(component.outputPins, "Q");
  const value = qPin ? pinValue(qPin) : "X";
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (
    !clipped
    || screenRect.w < 180
    || screenRect.h < 110
  ) {
    return;
  }

  const color = valueColor(value);
  const panelWidth = screenRect.w * 0.7;
  const panelHeight = screenRect.h * 0.56;
  if (panelWidth < 126 || panelHeight < 62) return;

  const panel = {
    x: screenRect.x + (screenRect.w - panelWidth) / 2,
    y: screenRect.y + (screenRect.h - panelHeight) / 2,
    w: panelWidth,
    h: panelHeight,
  };
  const groupedBits = typeof value === "string" && value.length > 1
    ? (value.match(/.{1,8}/g) || [value]).join(" ")
    : value || "X";

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  drawScreenRoundedRect(
    panel,
    `rgba(${color.join(",")}, 0.12)`,
    `rgb(${color.join(",")})`,
    Math.max(1.5, Math.min(panelWidth, panelHeight) * 0.012),
    Math.min(panelWidth, panelHeight) * 0.07,
  );
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  ctx.font = `700 ${Math.floor(panelHeight * 0.11)}px Arial, Helvetica, sans-serif`;
  ctx.fillStyle = "rgba(238, 244, 255, 0.72)";
  const width = Number(component.type.match(/^Register<(\d+)>$/)?.[1] || 32);
  ctx.fillText(
    width === 32 ? "STORED WORD" : `STORED ${width}-BIT VALUE`,
    panel.x + panel.w / 2,
    panel.y + panel.h * 0.2,
  );
  ctx.font = `800 ${Math.floor(
    Math.min(panelHeight * 0.31, panelWidth * 0.12)
  )}px ui-monospace, SFMono-Regular, Consolas, monospace`;
  ctx.fillStyle = `rgb(${color.join(",")})`;
  ctx.fillText(
    signalDisplay(value),
    panel.x + panel.w / 2,
    panel.y + panel.h * 0.51,
  );
  ctx.font = `600 ${Math.floor(
    Math.min(panelHeight * 0.12, panelWidth * 0.036)
  )}px ui-monospace, SFMono-Regular, Consolas, monospace`;
  ctx.fillStyle = "rgba(238, 244, 255, 0.68)";
  ctx.fillText(
    groupedBits,
    panel.x + panel.w / 2,
    panel.y + panel.h * 0.79,
  );
  ctx.restore();
}

function drawConstantValueContents(component, parts) {
  const outPin = pinByName(component.outputPins, "OUT");
  const value = constantSignalValue(component, outPin);
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 32 || screenRect.h < 18) return;

  const display = signalDisplay(value);
  const fontSize = Math.floor(Math.min(screenRect.h * 0.48, screenRect.w * 0.14, 72));
  if (fontSize < 7) return;

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  ctx.font = `800 ${fontSize}px ui-monospace, SFMono-Regular, Consolas, monospace`;
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  ctx.lineJoin = "round";
  ctx.strokeStyle = "rgba(8, 12, 18, 0.82)";
  ctx.lineWidth = Math.max(2, fontSize * 0.08);
  ctx.strokeText(display, screenRect.x + screenRect.w / 2, screenRect.y + screenRect.h / 2);
  ctx.fillStyle = `rgb(${valueColor(value).join(",")})`;
  ctx.fillText(display, screenRect.x + screenRect.w / 2, screenRect.y + screenRect.h / 2);
  ctx.restore();
}

function drawClockGeneratorContents(component, parts) {
  const clkPin = pinByName(component.outputPins, "CLK_OUT");
  const value = clkPin ? pinValue(clkPin) : "X";
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 42 || screenRect.h < 24) return;

  const padX = Math.max(7, screenRect.w * 0.12);
  const padY = Math.max(5, screenRect.h * 0.18);
  const left = screenRect.x + padX;
  const right = screenRect.x + screenRect.w - padX;
  const top = screenRect.y + padY;
  const bottom = screenRect.y + screenRect.h - padY;
  const highY = top;
  const lowY = bottom;
  const color = `rgb(${valueColor(value).join(",")})`;
  const segments = 8;
  const step = (right - left) / segments;

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  ctx.strokeStyle = color;
  ctx.lineWidth = Math.max(1.5, Math.min(4, Math.min(screenRect.w, screenRect.h) * 0.045));
  ctx.lineJoin = "round";
  ctx.lineCap = "round";
  ctx.beginPath();
  let previousY = value === "1" ? highY : lowY;
  for (let segment = 0; segment < segments; segment += 1) {
    const fromRight = segments - 1 - segment;
    const high = value === "1" ? fromRight % 2 === 0 : fromRight % 2 !== 0;
    const y = high ? highY : lowY;
    const x0 = left + segment * step;
    const x1 = x0 + step;
    if (segment === 0) ctx.moveTo(x0, y);
    else {
      ctx.lineTo(x0, previousY);
      ctx.lineTo(x0, y);
    }
    ctx.lineTo(x1, y);
    previousY = y;
  }
  ctx.stroke();

  const badgeSize = clamp(Math.min(screenRect.w, screenRect.h) * 0.28, 12, 34);
  const badge = {
    x: screenRect.x + screenRect.w / 2 - badgeSize / 2,
    y: screenRect.y + screenRect.h / 2 - badgeSize / 2,
    w: badgeSize,
    h: badgeSize,
  };
  drawScreenRoundedRect(badge, "rgba(8, 12, 18, 0.78)", color, Math.max(1, badgeSize * 0.08), badgeSize * 0.18);
  ctx.font = `800 ${Math.floor(badgeSize * 0.58)}px Arial, Helvetica, sans-serif`;
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  ctx.fillStyle = color;
  ctx.fillText(value[0] || "X", badge.x + badge.w / 2, badge.y + badge.h / 2);
  ctx.restore();
}

function drawRegisterFileContents(component, parts) {
  const state = app.componentStates.get(component.id);
  if (!state || !Array.isArray(state.registers) || !state.registers.length) {
    drawUnavailableState(component, parts, state);
    return;
  }

  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 96 || screenRect.h < 72) return;

  const sideInset = Math.min(
    screenRect.w * 0.18,
    Math.max(8, component.rect.w * component.boundaryRatio * app.camera.zoom * 0.72),
  );
  const padY = screenRect.h * 0.055;
  const gridRect = {
    x: screenRect.x + sideInset,
    y: screenRect.y + padY,
    w: screenRect.w - sideInset * 2,
    h: screenRect.h - padY * 2,
  };
  if (gridRect.w < 72 || gridRect.h < 54) return;

  const gap = Math.min(gridRect.w, gridRect.h) * 0.008;
  const cols = Math.min(REGISTER_GRID_COLS, state.registers.length);
  const rows = Math.ceil(state.registers.length / cols);
  const cellW = (gridRect.w - gap * (cols - 1)) / cols;
  const cellH = (gridRect.h - gap * (rows - 1)) / rows;
  if (cellW < 16 || cellH < 9) return;

  const ports = state.ports || {};
  const rs1 = parseKnownBinary(ports.RS1_ADDR && ports.RS1_ADDR.value);
  const rs2 = parseKnownBinary(ports.RS2_ADDR && ports.RS2_ADDR.value);
  const rd = parseKnownBinary(ports.RD_ADDR && ports.RD_ADDR.value);
  const writeActive = ports.REG_WRITE && ports.REG_WRITE.value === "1";
  const highlightByRegister = new Map();
  if (rs1 != null) highlightByRegister.set(rs1, [...(highlightByRegister.get(rs1) || []), "rgb(64, 156, 255)"]);
  if (rs2 != null) highlightByRegister.set(rs2, [...(highlightByRegister.get(rs2) || []), "rgb(89, 214, 141)"]);
  if (writeActive && rd != null && rd !== 0) highlightByRegister.set(rd, [...(highlightByRegister.get(rd) || []), "rgb(255, 184, 77)"]);

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();

  const labelFont = clamp(Math.min(cellW * 0.18, cellH * 0.32), 5, 12);
  const valueFont = clamp(Math.min(cellW * 0.18, cellH * 0.38), 5, 13);
  const radius = Math.min(4, cellW * 0.12, cellH * 0.25);

  for (let index = 0; index < state.registers.length; index += 1) {
    const col = index % cols;
    const row = Math.floor(index / cols);
    const cell = {
      x: gridRect.x + col * (cellW + gap),
      y: gridRect.y + row * (cellH + gap),
      w: cellW,
      h: cellH,
    };
    const register = state.registers[index];
    const value = registerWordDisplay(register);
    const valueRgb = valueColor(register && register.bits ? register.bits : "X");
    const highlights = highlightByRegister.get(index) || [];

    drawScreenRoundedRect(
      cell,
      index === 0 ? "rgba(8, 12, 18, 0.66)" : "rgba(8, 12, 18, 0.48)",
      highlights.length ? highlights[0] : "rgba(238, 244, 255, 0.16)",
      highlights.length ? Math.max(1.2, Math.min(2.5, cellH * 0.08)) : 0.7,
      radius,
    );

    if (highlights.length > 1) {
      const barHeight = Math.max(1, Math.min(3, cellH * 0.08));
      highlights.slice(1).forEach((color, highlightIndex) => {
        ctx.fillStyle = color;
        ctx.fillRect(cell.x + 2, cell.y + 2 + highlightIndex * (barHeight + 1), cell.w - 4, barHeight);
      });
    }

    ctx.font = `600 ${Math.floor(labelFont)}px Arial, Helvetica, sans-serif`;
    ctx.fillStyle = index === 0 ? "rgba(238, 244, 255, 0.58)" : "rgba(238, 244, 255, 0.74)";
    ctx.textAlign = "left";
    ctx.textBaseline = "top";
    ctx.fillText(`x${index}`, cell.x + Math.max(3, cell.w * 0.06), cell.y + Math.max(2, cell.h * 0.08));

    ctx.font = `700 ${Math.floor(valueFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
    ctx.fillStyle = `rgb(${valueRgb.join(",")})`;
    ctx.textAlign = "right";
    ctx.textBaseline = "bottom";
    const fittedValue = ellipsizeText(value, Math.max(0, cell.w - 6));
    if (fittedValue) ctx.fillText(fittedValue, cell.x + cell.w - Math.max(3, cell.w * 0.06), cell.y + cell.h - Math.max(2, cell.h * 0.08));
  }

  ctx.restore();
}

function memoryRowsForDisplay(state) {
  return window.CircuitMemoryView.rows(state);
}

function memoryScrollOffset(componentId, maxOffset) {
  const raw = Math.floor(Number(app.memoryScrollOffsets.get(componentId)) || 0);
  const offset = clamp(raw, 0, maxOffset);
  if (offset !== raw) app.memoryScrollOffsets.set(componentId, offset);
  return offset;
}

function setMemoryScrollOffset(componentId, offset, maxOffset) {
  app.memoryFollowing.set(componentId, false);
  app.memoryScrollOffsets.set(componentId, clamp(Math.floor(Number(offset) || 0), 0, maxOffset));
  updateInspector();
  requestRender();
}

function hitMemoryScrollControl(screenPoint) {
  for (let index = app.memoryScrollControls.length - 1; index >= 0; index -= 1) {
    const control = app.memoryScrollControls[index];
    if (pointInRect(screenPoint, control.rect)) return control;
  }
  return null;
}

function applyMemoryScrollControl(control) {
  if (!control || !control.enabled) return;
  const current = memoryScrollOffset(control.componentId, control.maxOffset);
  const delta = control.direction === "up" ? -control.step : control.step;
  setMemoryScrollOffset(control.componentId, current + delta, control.maxOffset);
}

function drawMemoryScrollTriangle(rect, direction, enabled) {
  drawScreenRoundedRect(
    rect,
    enabled ? "rgba(8, 12, 18, 0.58)" : "rgba(8, 12, 18, 0.40)",
    enabled ? "rgba(238, 244, 255, 0.22)" : "rgba(238, 244, 255, 0.16)",
    0.8,
    3,
  );

  const cx = rect.x + rect.w / 2;
  const cy = rect.y + rect.h / 2;
  const halfW = rect.w * 0.24;
  const halfH = rect.h * 0.22;
  ctx.beginPath();
  if (direction === "up") {
    ctx.moveTo(cx, cy - halfH);
    ctx.lineTo(cx - halfW, cy + halfH);
    ctx.lineTo(cx + halfW, cy + halfH);
  } else {
    ctx.moveTo(cx, cy + halfH);
    ctx.lineTo(cx - halfW, cy - halfH);
    ctx.lineTo(cx + halfW, cy - halfH);
  }
  ctx.closePath();
  ctx.fillStyle = enabled ? "rgba(238, 244, 255, 0.88)" : "rgba(238, 244, 255, 0.42)";
  ctx.fill();
}

function drawMemoryScrollControls(componentId, controlRect, offset, maxOffset, step) {
  const buttonSize = Math.min(controlRect.h * 0.78, controlRect.w * 0.075);
  if (buttonSize < 4) return;
  const gap = buttonSize * 0.38;
  const y = controlRect.y + (controlRect.h - buttonSize) / 2;
  const upRect = {
    x: controlRect.x + controlRect.w / 2 - buttonSize - gap / 2,
    y,
    w: buttonSize,
    h: buttonSize,
  };
  const downRect = {
    x: controlRect.x + controlRect.w / 2 + gap / 2,
    y,
    w: buttonSize,
    h: buttonSize,
  };
  const upEnabled = offset > 0;
  const downEnabled = offset < maxOffset;

  drawMemoryScrollTriangle(upRect, "up", upEnabled);
  drawMemoryScrollTriangle(downRect, "down", downEnabled);
  app.memoryScrollControls.push({ componentId, direction: "up", rect: upRect, enabled: upEnabled, maxOffset, step });
  app.memoryScrollControls.push({ componentId, direction: "down", rect: downRect, enabled: downEnabled, maxOffset, step });
}

// One memory shared by instruction fetches and data accesses: two panels,
// instructions on the left (disassembled, around the latest fetch) and data on
// the right (around the latest data access).
function drawUnifiedMemoryContents(component, parts, state) {
  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 200 || screenRect.h < 86) return;
  const inset = Math.min(screenRect.w * 0.12, Math.max(screenRect.w * 0.06,
    component.rect.w * component.boundaryRatio * app.camera.zoom));
  const padY = screenRect.h * 0.055;
  const area = {x: screenRect.x + inset, y: screenRect.y + padY,
                w: screenRect.w - inset * 2, h: screenRect.h - padY * 2};
  const gap = area.w * 0.04;
  const panelW = (area.w - gap) / 2;
  if (panelW < 90 || area.h < 62) return;
  const transactionStyle = window.CircuitMemoryView.transactionStyle(state);
  const modeColor = transactionStyle?.color ?? "rgba(238, 244, 255, 0.65)";
  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();
  [["INSTRUCTIONS", state.instructionSide, true], ["DATA", state.dataSide, false]].forEach(([title, side, code], panel) => {
    const rect = {x: area.x + panel * (panelW + gap), y: area.y, w: panelW, h: area.h};
    const headerH = rect.h * 0.16;
    const address = side && side.address != null ? side.address : null;
    const activeBase = address == null ? null : address - address % 4;
    drawScreenRoundedRect({x: rect.x, y: rect.y, w: rect.w, h: headerH}, "rgba(8, 12, 18, 0.54)",
      "rgba(238, 244, 255, 0.18)", 1, 4);
    const headerFont = Math.min(headerH * 0.42, rect.w * 0.07, MAX_COMPONENT_FONT_PX);
    ctx.font = `700 ${Math.floor(headerFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
    ctx.textBaseline = "middle";
    ctx.textAlign = "left";
    ctx.fillStyle = "rgba(238, 244, 255, 0.84)";
    ctx.fillText(title, rect.x + 7, rect.y + headerH / 2);
    ctx.textAlign = "right";
    ctx.fillStyle = address == null ? "rgba(238, 244, 255, 0.45)" : modeColor;
    ctx.fillText(address == null ? "NO ACCESS" : address.toString(16).toUpperCase().padStart(8, "0"),
      rect.x + rect.w - 7, rect.y + headerH / 2);
    const words = (side && side.words) || [];
    const tableY = rect.y + headerH + rect.h * 0.02;
    const tableH = rect.y + rect.h - tableY;
    const visible = Math.min(words.length, MEMORY_WORD_WINDOW_ROWS);
    const centre = Math.max(0, words.findIndex(row => row.address === activeBase));
    const first = Math.max(0, Math.min(centre - Math.floor(visible / 2), words.length - visible));
    const rowH = visible ? tableH / visible : tableH;
    const rowFont = Math.min(rowH * 0.46, rect.w * 0.06, MAX_COMPONENT_FONT_PX);
    const addressW = rect.w * (code ? 0.3 : 0.45);
    words.slice(first, first + visible).forEach((row, index) => {
      const rowRect = {x: rect.x, y: tableY + index * rowH, w: rect.w, h: Math.max(0, rowH * 0.88)};
      const active = row.address === activeBase;
      drawScreenRoundedRect(rowRect, active ? "rgba(21, 42, 64, 0.78)" : "rgba(8, 12, 18, 0.42)",
        active ? modeColor : "rgba(238, 244, 255, 0.13)", active ? 1.5 : 0.7, 3);
      ctx.font = `700 ${Math.floor(rowFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
      ctx.textBaseline = "middle";
      ctx.textAlign = "left";
      ctx.fillStyle = "rgba(238, 244, 255, 0.62)";
      ctx.fillText((row.addressHex || "0x????????").replace(/^0x/i, ""), rowRect.x + 6, rowRect.y + rowRect.h / 2);
      const value = code && row.instructionText ? row.instructionText : registerWordDisplay(row);
      ctx.fillStyle = `rgb(${valueColor(row.bits || "X").join(",")})`;
      ctx.textAlign = code ? "left" : "right";
      const fitted = ellipsizeText(value, Math.max(0, rect.w - addressW - 12));
      if (fitted) ctx.fillText(fitted, code ? rowRect.x + addressW + 4 : rowRect.x + rowRect.w - 6, rowRect.y + rowRect.h / 2);
    });
  });
  ctx.restore();
}

function drawUnavailableState(component, parts, state) {
  const rect = rectToScreenRect(parts.bodyRect);
  if (rect.w < 100 || rect.h < 36) return;
  ctx.save();
  ctx.font = `${Math.min(14, rect.w / 15)}px system-ui, sans-serif`;
  ctx.fillStyle = "rgba(238, 244, 255, 0.65)";
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  ctx.fillText(state ? "State not recorded" : "Loading state…", rect.x + rect.w / 2, rect.y + rect.h / 2, rect.w * 0.9);
  ctx.restore();
}

function drawMemoryContents(component, parts) {
  const state = app.componentStates.get(component.id);
  if (!state || !state.supported) {
    drawUnavailableState(component, parts, state);
    return;
  }
  if (state.memoryRole === "unified" && state.instructionSide && state.dataSide) {
    drawUnifiedMemoryContents(component, parts, state);
    return;
  }

  const screenRect = rectToScreenRect(parts.bodyRect);
  const clipped = clipScreenRect(screenRect, 0);
  if (!clipped || screenRect.w < 140 || screenRect.h < 86) return;

  const sideInset = Math.min(
    screenRect.w * 0.24,
    Math.max(screenRect.w * 0.13, component.rect.w * component.boundaryRatio * app.camera.zoom),
  );
  const padY = screenRect.h * 0.055;
  const rect = {
    x: screenRect.x + sideInset,
    y: screenRect.y + padY,
    w: screenRect.w - sideInset * 2,
    h: screenRect.h - padY * 2,
  };
  if (rect.w < 100 || rect.h < 62) return;

  const ports = state.ports || {};
  const transaction = Boolean(ports.REQ_VALID);
  const response = ports.RSP_VALID?.value === "1";
  const status = ports.RSP_STATUS?.value || "";
  const transactionStyle = window.CircuitMemoryView.transactionStyle(state);
  const fault = transactionStyle ? (transactionStyle.fault ? "1" : "0") : transaction
    ? (response && /^[01]{3}$/.test(status) && parseInt(status, 2) !== 0 ? "1" : "0")
    : (ports.FAULT || ports.ERROR)?.value;
  const readActive = ports.READ_EN?.value === "1" || ports.READ_VALID?.value === "1"
    || (ports.CE_N?.value === "0" && ports.OE_N?.value === "0" && ports.WE_N?.value !== "0");
  const writeActive = (ports.WRITE_EN || ports.WE)?.value === "1"
    || (ports.CE_N?.value === "0" && ports.WE_N?.value === "0");
  const accessMode = transaction
    ? ports.RST?.value === "1" ? "RESET" : response ? "RESPONSE" : ports.REQ_READY?.value === "1" ? "READY" : "BUSY"
    : ports.BUSY?.value === "1" ? "BUSY"
    : writeActive && readActive ? "WRITE+READ" : writeActive ? "WRITE" : readActive ? "READ"
    : ports.ROW_OPEN?.value === "1" ? "ROW OPEN"
    : ports.WRITE_ENABLED?.value === "1" ? "WRITE ENABLED" : "IDLE";
  const errorLabel = transaction ? `ERROR ${parseInt(status, 2)}` : ports.ERROR ? "ERROR" : "FAULT";
  const mode = transactionStyle?.mode ?? (fault === "1" ? (accessMode === "IDLE" ? errorLabel : `${errorLabel} ${accessMode}`) : accessMode);
  const modeColor = transactionStyle?.color ?? (fault === "1"
    ? "rgb(211, 47, 47)"
    : writeActive && readActive
      ? "rgb(124, 197, 255)"
      : writeActive
      ? "rgb(255, 184, 77)"
      : readActive
        ? "rgb(89, 214, 141)"
        : "rgba(238, 244, 255, 0.65)");
  const activeHex = state.activeAddress != null ? `ADDR ${state.activeAddress.toString(16).toUpperCase().padStart(8, "0")}`
    : ports.CMD ? "SNAPSHOT (BYTE ADDRESSES)" : state.transaction ? "NO ACTIVE ACCESS" : "ADDR XXXXXXXX";
  const showingInstructions = state.memoryRole === "instruction";
  const headerH = rect.h * 0.18;
  const headerGap = rect.h * 0.01;
  const tableY = rect.y + headerH + headerGap;
  const tableH = Math.max(0, rect.h - headerH - headerGap);
  const rows = memoryRowsForDisplay(state);
  const visibleRowCount = Math.min(rows.length, MEMORY_WORD_WINDOW_ROWS);
  const showScrollControls = rows.length >= MEMORY_WORD_WINDOW_ROWS;
  const scrollable = rows.length > visibleRowCount;
  const scrollControlH = showScrollControls ? tableH * 0.16 : 0;
  const scrollControlGap = showScrollControls ? tableH * 0.015 : 0;
  const rowsAreaH = Math.max(0, tableH - scrollControlH - scrollControlGap);
  const maxOffset = Math.max(0, rows.length - visibleRowCount);
  let offset = memoryScrollOffset(component.id, maxOffset);
  if (app.memoryFollowing.get(component.id) !== false && state.windowActive) {
    const activeIndex = rows.findIndex(row => row.address === state.activeBaseAddress);
    if (activeIndex >= 0) {
      offset = clamp(activeIndex - Math.floor(visibleRowCount / 2), 0, maxOffset);
      app.memoryScrollOffsets.set(component.id, offset);
    }
  }
  const shownRows = rows.slice(offset, offset + visibleRowCount);
  const rowH = visibleRowCount ? rowsAreaH / visibleRowCount : rowsAreaH;
  const rowGap = rowH * 0.12;
  const activeBase = state.activeBaseAddress;

  ctx.save();
  ctx.beginPath();
  ctx.rect(clipped.x, clipped.y, clipped.w, clipped.h);
  ctx.clip();

  drawScreenRoundedRect(
    { x: rect.x, y: rect.y, w: rect.w, h: headerH },
    "rgba(8, 12, 18, 0.54)",
    fault === "1" ? "rgba(211, 47, 47, 0.9)" : "rgba(238, 244, 255, 0.18)",
    1,
    4,
  );
  const headerFont = Math.min(Math.min(headerH * 0.42, rect.w * 0.045), MAX_COMPONENT_FONT_PX);
  ctx.font = `700 ${Math.floor(headerFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
  ctx.textBaseline = "middle";
  ctx.textAlign = "left";
  ctx.fillStyle = "rgba(238, 244, 255, 0.84)";
  const memoryHeader = state.manualPage ? `PAGE ${state.pageAddress.toString(16).toUpperCase().padStart(8, "0")}` : activeHex;
  const modeWidth = ctx.measureText(mode).width;
  ctx.fillText(ellipsizeText(memoryHeader, Math.max(0, rect.w - modeWidth - 24)), rect.x + 7, rect.y + headerH / 2);
  ctx.textAlign = "right";
  ctx.fillStyle = modeColor;
  ctx.fillText(mode, rect.x + rect.w - 7, rect.y + headerH / 2);

  const addressW = showingInstructions ? rect.w * 0.33 : rect.w * 0.43;
  const valueW = rect.w - addressW;
  const rowFont = Math.min(Math.min(rowH * 0.46, rect.w * 0.04), MAX_COMPONENT_FONT_PX);

  shownRows.forEach((row, index) => {
    const rowRect = {
      x: rect.x,
      y: tableY + index * rowH,
      w: rect.w,
      h: Math.max(0, rowH - rowGap),
    };
    const active = state.windowActive && activeBase != null && row.address === activeBase;
    const value = showingInstructions && row.instructionText ? row.instructionText : registerWordDisplay(row);
    const valueRgb = valueColor(row.bits || "X");
    drawScreenRoundedRect(
      rowRect,
      active ? "rgba(21, 42, 64, 0.78)" : "rgba(8, 12, 18, 0.42)",
      active ? modeColor : "rgba(238, 244, 255, 0.13)",
      active ? 1.5 : 0.7,
      3,
    );
    ctx.font = `700 ${Math.floor(rowFont)}px ui-monospace, SFMono-Regular, Consolas, monospace`;
    ctx.textBaseline = "middle";
    ctx.textAlign = "left";
    ctx.fillStyle = row.source === "touched" ? "rgba(238, 244, 255, 0.82)" : "rgba(238, 244, 255, 0.62)";
    ctx.fillText((row.addressHex || "0x????????").replace(/^0x/i, ""), rowRect.x + 7, rowRect.y + rowRect.h / 2);
    ctx.textAlign = showingInstructions ? "left" : "right";
    ctx.fillStyle = `rgb(${valueRgb.join(",")})`;
    const fitted = ellipsizeText(value, Math.max(0, valueW - 12));
    if (fitted) {
      const valueX = showingInstructions ? rowRect.x + addressW + 6 : rowRect.x + rowRect.w - 7;
      ctx.fillText(fitted, valueX, rowRect.y + rowRect.h / 2);
    }
  });

  if (!rows.length) {
    ctx.font = `700 ${Math.floor(Math.min(rect.h * 0.12, MAX_COMPONENT_FONT_PX))}px Arial, Helvetica, sans-serif`;
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    ctx.fillStyle = "rgba(238, 244, 255, 0.58)";
    ctx.fillText("0 touched words", rect.x + rect.w / 2, tableY + rowsAreaH / 2);
  }

  if (showScrollControls) {
    drawMemoryScrollControls(
      component.id,
      { x: rect.x, y: tableY + rowsAreaH + scrollControlGap, w: rect.w, h: scrollControlH },
      offset,
      maxOffset,
      1,
    );
  }

  ctx.restore();
}

function drawComponentBackground(component, vr) {
  if (!component.rect || !rectIntersects(component.rect, vr)) return false;
  const parts = componentDrawParts(component);
  drawDefaultComponentBackground(parts);
  return true;
}

function drawComponentForeground(component, vr) {
  if (!component.rect || !rectIntersects(component.rect, vr)) return;
  const parts = componentDrawParts(component);
  drawDefaultComponentForeground(component, parts);
  const gateKind = basicLogicGateKind(component);
  const view = deviceViewComponent(component);
  const showAbstraction = !deviceViewsEnabled() || view;
  // A closed word gate (behavioral, or planned collapsed) is its symbol.
  if (gateKind && showAbstraction && !componentOpen(component)) {
    drawLogicGateSymbol(component, parts, gateKind);
    const width = wordGateWidth(component);
    if (width) drawWordGateWidth(component, parts, width);
  }
  if (component.type === "ClockGenerator") drawClockGeneratorContents(component, parts);
  if (component.type === "ConstantValue") drawConstantValueContents(component, parts);
  if (component.type === "BitSplitter") drawBitSplitterContents(component, parts);
  if (component.type === "BitJoiner") drawBitJoinerContents(component, parts);
  if (component.type === "Rewire") drawRewireContents(component, parts);
  if (CircuitDeviceView.supports(component) && showAbstraction && !componentOpen(component)) {
    const rect = rectToScreenRect(parts.bodyRect);
    CircuitDeviceView.draw(ctx,{x:rect.x+rect.w*.06,y:rect.y+rect.h*.12,w:rect.w*.88,h:rect.h*.8},app.componentStates.get(component.id));
  }
  if (showAbstraction) drawMemoryCellValue(component, parts);
  if (showAbstraction && (view || component.fidelity === "behavioral")) {
    if (component.visualAbstraction==='register' || /^Register<\d+>$/.test(component.type)) {
      drawRegisterValue(component, parts);
    }
    if ((component.visualAbstraction==='register-file' || component.registerView || component.type === "RegisterFile32x32")) {
      drawRegisterFileContents(component, parts);
    }
    if (component.visualAbstraction==='memory' || isMemoryArrayType(component.type)) {
      drawMemoryContents(component, parts);
    }
  }

  for (const pin of [...component.inputPins, ...component.outputPins]) drawPin(pin);
}

function drawComponent(component, vr) {
  if (!drawComponentBackground(component, vr)) return;
  if (!componentCanDescend(component)) return;
  if (!hasChildren(component) || componentOpen(component)) {
    drawComponentGrid(component, vr);
    drawOwnedWires(component.id, vr);
    for (const childId of component.childIds) {
      const child = app.components.get(childId);
      if (child) drawComponent(child, vr);
    }
  }
  drawComponentForeground(component, vr);
}

function drawPin(pin) {
  const center = worldToScreen(pin.pos);
  if (!Number.isFinite(center.x) || !Number.isFinite(center.y)) return;
  const screenPoints = pin.relPoints.map((rel) => ({
    x: center.x + rel.x * app.camera.zoom,
    y: center.y + rel.y * app.camera.zoom,
  }));
  const pinScreenBounds = screenPoints.reduce(
    (bounds, point) => ({
      minX: Math.min(bounds.minX, point.x),
      minY: Math.min(bounds.minY, point.y),
      maxX: Math.max(bounds.maxX, point.x),
      maxY: Math.max(bounds.maxY, point.y),
    }),
    { minX: Infinity, minY: Infinity, maxX: -Infinity, maxY: -Infinity },
  );
  const pinScreenRect = {
    x: pinScreenBounds.minX,
    y: pinScreenBounds.minY,
    w: pinScreenBounds.maxX - pinScreenBounds.minX,
    h: pinScreenBounds.maxY - pinScreenBounds.minY,
  };
  const clippedPinRect = clipScreenRect(pinScreenRect);
  if (!clippedPinRect) return;

  const color = `rgb(${valueColor(pinValue(pin)).join(",")})`;
  ctx.fillStyle = color;
  const stateColor = valueColor(pinValue(pin));
  if (pinScreenRect.w > MAX_DIRECT_CANVAS_SIZE_PX || pinScreenRect.h > MAX_DIRECT_CANVAS_SIZE_PX) {
    ctx.fillRect(clippedPinRect.x, clippedPinRect.y, clippedPinRect.w, clippedPinRect.h);
  } else {
    ctx.beginPath();
    screenPoints.forEach((point, index) => {
      if (index === 0) ctx.moveTo(point.x, point.y);
      else ctx.lineTo(point.x, point.y);
    });
    ctx.closePath();
    ctx.fill();
  }
  if ((isHovered("pin", pin.id) || isSelectedPin(pin.id)) && pinScreenRect.w <= MAX_DIRECT_CANVAS_SIZE_PX && pinScreenRect.h <= MAX_DIRECT_CANVAS_SIZE_PX) {
    ctx.strokeStyle = "rgb(255, 255, 0)";
    ctx.lineWidth = 2;
    ctx.stroke();
  }

  if (pinScreenRect.w <= MAX_DIRECT_CANVAS_SIZE_PX && pinScreenRect.h <= MAX_DIRECT_CANVAS_SIZE_PX) {
    const label = pin.width === 1 ? pin.name : `${pin.name}[${pin.width}]`;
    const fontSize = Math.floor(Math.min(
      pinScreenRect.h * 0.26,
      pinScreenRect.w * 0.22,
    ));
    drawTextInsidePolygon(
      label,
      screenPoints,
      pinScreenRect.w * 0.58,
      fontSize,
      contrastingTextColor(stateColor),
    );
  }
}

function render() {
  app.renderScheduled = false;
  resizeCanvas();
  updateCameraAnimation(performance.now());
  if (app.geometryDirty) computeGeometry();
  scheduleVisibleTopology();

  // Matches --canvas-bg in styles.css.
  ctx.fillStyle = "rgb(20, 23, 29)";
  ctx.fillRect(0, 0, app.width, app.height);
  drawGrid();

  const vr = viewRect();
  const root = app.components.get(app.rootId);
  app.memoryScrollControls = [];
  if (root) drawComponent(root, vr);
  drawWireOverlay(vr);

  if (app.playing && !app.stateRequestInFlight && performance.now() - app.lastPlaybackTick > app.playbackInterval) {
    app.lastPlaybackTick = performance.now();
    // A recorded game plays on, simulating as it goes.
    if (game && app.currentIndex >= app.timestampCount - 1) {
      if (!game.busy && !game.playStep) {
        game.playStep = true;
        gameStep(1).catch((error) => { setPlaying(false); showError(error); }).finally(() => { game.playStep = false; });
      }
    } else if (app.currentIndex >= app.timestampCount - 1) setPlaying(false);
    else {
      setStateIndex(app.currentIndex + 1).catch((error) => {
        setPlaying(false);
        showError(error);
      });
    }
  }

  if (app.playing || app.cameraAnimation) requestRender();
}

function requestRender() {
  if (app.renderScheduled) return;
  app.renderScheduled = true;
  requestAnimationFrame(render);
}

function distanceToPathSq(world, path) {
  let best = Infinity;
  for (let index = 0; index < path.length - 1; index += 1) {
    const p1 = path[index];
    const p2 = path[index + 1];
    const line = { x: p2.x - p1.x, y: p2.y - p1.y };
    const lenSq = line.x * line.x + line.y * line.y;
    if (lenSq === 0) continue;
    const point = { x: world.x - p1.x, y: world.y - p1.y };
    const t = Math.max(0, Math.min(1, (point.x * line.x + point.y * line.y) / lenSq));
    const projection = { x: p1.x + line.x * t, y: p1.y + line.y * t };
    best = Math.min(best, distSq(world, projection));
  }
  return best;
}

function wireHit(wire, world) {
  if (!wire.paths) return false;
  const maxStrokePx = wire.paths.reduce((maxWidth, segment) => Math.max(maxWidth, wireStrokePx(segment, false)), 0);
  const thresholdSq = (Math.max(7, maxStrokePx + WIRE_HIT_PADDING_PX) / app.camera.zoom) ** 2;
  return wire.paths.some((path) => distanceToPathSq(world, path.points) < thresholdSq);
}

function hoveredBorder(component, world) {
  if (!component || !component.rect || !pointInRect(world, component.rect)) return null;
  if (!component.parentId) return null;
  const threshold = 5 / app.camera.zoom;
  const onLeft = Math.abs(world.x - component.rect.x) < threshold;
  const onRight = Math.abs(world.x - (component.rect.x + component.rect.w)) < threshold;
  const onTop = Math.abs(world.y - component.rect.y) < threshold;
  const onBottom = Math.abs(world.y - (component.rect.y + component.rect.h)) < threshold;
  const inY = world.y > component.rect.y && world.y < component.rect.y + component.rect.h;
  const inX = world.x > component.rect.x && world.x < component.rect.x + component.rect.w;
  if (onLeft && inY) return "left";
  if (onRight && inY) return "right";
  if (onTop && inX) return "top";
  if (onBottom && inX) return "bottom";
  return null;
}

function updateCursor(world) {
  if (app.interaction) return;
  if (app.hover && app.hover.type === "memory-scroll") {
    canvas.style.cursor = app.hover.enabled ? "pointer" : "default";
    return;
  }
  if (app.hover && app.hover.type === "component") {
    const border = hoveredBorder(app.components.get(app.hover.id), world);
    if (border === "left" || border === "right") {
      canvas.style.cursor = "ew-resize";
      return;
    }
    if (border === "top" || border === "bottom") {
      canvas.style.cursor = "ns-resize";
      return;
    }
    canvas.style.cursor = "grab";
    return;
  }
  canvas.style.cursor = app.hover ? "pointer" : "default";
}

function updateHover(screenPoint) {
  if (app.interaction || !app.pinIndex) return;
  const world = screenToWorld(screenPoint);
  const scrollControl = hitMemoryScrollControl(screenPoint);
  let hover = scrollControl
    ? { type: "memory-scroll", id: scrollControl.componentId, direction: scrollControl.direction, enabled: scrollControl.enabled }
    : null;

  if (!hover) {
    const pinCandidates = app.pinIndex.queryPoint(world).sort((a, b) => b.z - a.z);
    for (const candidate of pinCandidates) {
      const pin = app.pins.get(candidate.id);
      const owner = pin && app.components.get(pin.componentId);
      if (pin && owner && componentDrawn(owner) && componentCanDescend(owner)
          && pointInRect(world, pin.rect, 4 / app.camera.zoom)) {
        hover = { type: "pin", id: pin.id };
        break;
      }
    }
  }

  if (!hover) {
    const wireCandidates = app.wireIndex.queryPoint(world).sort((a, b) => a.z - b.z);
    for (const candidate of wireCandidates) {
      const wire = app.wires.get(candidate.id);
      const owner = wire && app.components.get(wire.ownerId);
      if (wire && owner && componentOpen(owner) && componentDrawn(owner) && wireHit(wire, world)) {
        hover = { type: "wire", id: wire.id };
        break;
      }
    }
  }

  if (!hover) {
    const componentCandidates = app.componentIndex.queryPoint(world).sort((a, b) => b.z - a.z);
    for (const candidate of componentCandidates) {
      const component = app.components.get(candidate.id);
      if (component && componentDrawn(component) && pointInRect(world, component.rect)) {
        hover = { type: "component", id: component.id };
        break;
      }
    }
  }

  app.hover = hover;
  updateCursor(world);
  updateTooltip(screenPoint);
  requestRender();
}

function updateTooltip(screenPoint) {
  if (!app.hover || app.interaction) {
    tooltip.style.display = "none";
    return;
  }

  let text = "";
  if (app.hover.type === "pin") {
    const pin = app.pins.get(app.hover.id);
    const label = pin.width === 1 ? pin.name : `${pin.name}[${pin.width}]`;
    text = `${label} = ${pinValue(pin)}`;
  } else if (app.hover.type === "wire") {
    const wire = app.wires.get(app.hover.id);
    text = `${wire.name}[${wire.width}]=${wireValue(wire)}`;
  } else if (app.hover.type === "memory-scroll") {
    const component = app.components.get(app.hover.id);
    const direction = app.hover.direction === "up" ? "previous" : "next";
    const prefix = app.hover.enabled ? direction : `no ${direction}`;
    text = component ? `${component.name}: ${prefix} memory rows` : `${prefix} memory rows`;
  } else {
    const component = app.components.get(app.hover.id);
    text = `${component.name} (${component.type})`;
  }

  tooltip.textContent = text;
  tooltip.style.display = "block";
  const canvasRect = canvas.getBoundingClientRect();
  const pagePoint = {
    x: canvasRect.left + screenPoint.x,
    y: canvasRect.top + screenPoint.y,
  };
  const x = Math.min(window.innerWidth - tooltip.offsetWidth - 6, pagePoint.x + 14);
  const y = Math.min(window.innerHeight - tooltip.offsetHeight - 6, pagePoint.y + 14);
  tooltip.style.left = `${Math.max(4, x)}px`;
  tooltip.style.top = `${Math.max(4, y)}px`;
}

function selectedComponent() {
  return app.selection && app.selection.type === "component" ? app.components.get(app.selection.id) : null;
}

function selectedPin() {
  return app.selection && app.selection.type === "pin" ? app.pins.get(app.selection.id) : null;
}

function selectedWire() {
  return app.selection && app.selection.type === "wire" ? app.wires.get(app.selection.id) : null;
}

function setSelection(type, id) {
  if (deviceViewsEnabled() && type && id) {
    const owner = type === "component" ? app.components.get(id)
      : type === "pin" ? app.components.get(app.pins.get(id)?.componentId)
      : app.components.get(app.wires.get(id)?.ownerId);
    const outermost = outermostAbstraction(owner);
    if (outermost && (outermost !== owner || type === "wire")) {
      type = "component";
      id = outermost.id;
    }
  }
  const selectionChanged = !app.selection
    ? Boolean(type && id)
    : app.selection.type !== type || app.selection.id !== id;
  if (app.selection && selectionChanged) {
    commitLayoutTransaction();
  }
  app.selection = type && id ? { type, id } : null;
  if (app.selection && !app.compactView) app.inspectorOpen = true;
  app.selectedComponentId = type === "component" ? id : null;
  rebuildSelectionPath();
  if (app.explorer) {
    app.explorer.setSelected(
      type === "component" ? id : null,
    );
  }
  updateInspector();
  if (selectionChanged) {
    ui.inspectorBody.scrollTop = 0;
    ui.inspectorPath.scrollTop = 0;
    ui.inspectorPath.scrollLeft = 0;
  }
  requestRender();
}

function rebuildSelectionPath() {
  app.selectionPath = new Set();
  if (!app.selection) return;

  let component = null;
  if (app.selection.type === "component") component = app.components.get(app.selection.id);
  if (app.selection.type === "pin") {
    const pin = app.pins.get(app.selection.id);
    component = pin ? app.components.get(pin.componentId) : null;
  }
  if (app.selection.type === "wire") {
    const wire = app.wires.get(app.selection.id);
    component = wire ? app.components.get(wire.ownerId) : null;
  }

  while (component && !app.selectionPath.has(component.id)) {
    app.selectionPath.add(component.id);
    component = component.parentId ? app.components.get(component.parentId) : null;
  }
}

function setSelectedComponent(componentId) {
  setSelection(componentId ? "component" : null, componentId);
}

function componentPath(component) {
  const names = [];
  const seen = new Set();
  let current = component;
  while (current && !seen.has(current.id)) {
    seen.add(current.id);
    names.push(current.name);
    current = current.parentId ? app.components.get(current.parentId) : null;
  }
  return names.reverse().join(".");
}

function pinLabel(pin) {
  return pin.width === 1 ? pin.name : `${pin.name}[${pin.width}]`;
}

function pinValue(pin) {
  const values = app.state && app.state.pins;
  if (Array.isArray(values)) return values[pin.stateIndex] || "X";
  return (values && values[pin.id]) || "X";
}

function wireValue(wire) {
  const values = app.state && app.state.wires;
  if (Array.isArray(values)) return values[wire.stateIndex] || "X";
  return (values && values[wire.id]) || "X";
}

function pinPath(pin) {
  const component = app.components.get(pin.componentId);
  return component ? `${componentPath(component)}.${pin.name}` : pin.id;
}

function wirePath(wire) {
  const owner = app.components.get(wire.ownerId);
  return owner ? `${componentPath(owner)}.${wire.name}` : wire.id;
}

function setSectionVisible(section, visible) {
  section.classList.toggle("hidden", !visible);
}

function setInfoRows(container, rows) {
  container.textContent = "";
  rows.forEach(([label, value]) => {
    const labelNode = document.createElement("div");
    labelNode.className = "inspector-key";
    labelNode.textContent = label;
    const valueNode = document.createElement("div");
    valueNode.className = "inspector-data";
    valueNode.textContent = value == null || value === "" ? "-" : String(value);
    container.append(labelNode, valueNode);
  });
}

function pinEndpointSummary(pinId) {
  const pin = app.pins.get(pinId);
  return pin ? pinPath(pin) : pinId || "-";
}

function wireEndpointSummary(wire) {
  const sinks = (wire.sinkPinIds || []).map(pinEndpointSummary);
  return {
    source: pinEndpointSummary(wire.sourcePinId),
    sinks: sinks.length ? sinks.join("\n") : "-",
  };
}

function renderPinGroup(title, pins) {
  const group = document.createElement("div");
  group.className = "pin-group";
  const heading = document.createElement("div");
  heading.className = "pin-group-title";
  heading.textContent = title;
  group.appendChild(heading);
  if (!pins.length) {
    const empty = document.createElement("div");
    empty.className = "inspector-value";
    empty.textContent = "-";
    group.appendChild(empty);
    return group;
  }
  pins.forEach((pin) => {
    const row = document.createElement("button");
    row.type = "button";
    row.className = "pin-row";
    row.title = pinPath(pin);
    row.addEventListener("click", () => setSelection("pin", pin.id));

    const name = document.createElement("span");
    name.className = "pin-row-name";
    name.textContent = pinLabel(pin);
    const value = document.createElement("span");
    value.className = "pin-row-value";
    value.textContent = pinValue(pin);
    row.append(name, value);
    group.appendChild(row);
  });
  return group;
}

function renderComponentPins(component) {
  ui.componentPins.textContent = "";
  ui.componentPins.append(
    renderPinGroup("Inputs", component.inputPins),
    renderPinGroup("Outputs", component.outputPins),
  );
}

function setInspectorHeader(title, subtitle, path) {
  ui.inspectorTitle.textContent = title;
  ui.inspectorTitle.title = title;
  ui.inspectorSubtitle.textContent = subtitle;
  ui.inspectorSubtitle.title = subtitle;
  ui.inspectorPath.textContent = path;
  ui.inspectorPath.title = path;
}

function showComponentInspector(component) {
  const layoutKey = componentLayoutKey(component);
  const typeLayout = getLayoutFor(component);
  const color = typeLayout.color || component.baseColor || component.color || DEFAULT_COLOR;
  const minAspect = minAspectFor(component);
  const aspect = aspectFor(component, typeLayout.aspect_ratio ?? component.baseAspectRatio ?? component.aspectRatio, 1);
  const path = componentPath(component);

  const baseSubtitle = layoutKey === component.type
    ? `${component.type} | depth ${component.depth}`
    : `${component.type} | layout ${layoutKey} | depth ${component.depth}`;
  const selectionSubtitle = component.fidelity
    ? ` | ${component.fidelity} | ${component.implementationId}`
    : "";
  setInspectorHeader(
    component.name,
    `${baseSubtitle}${selectionSubtitle}`,
    path,
  );
  setSectionVisible(ui.selectionInfoSection, false);
  setSectionVisible(ui.componentPinsSection, true);
  setSectionVisible(ui.typeStyleSection, true);
  setSectionVisible(ui.layoutSection, true);
  renderComponentPins(component);
  renderMemoryInspector(component);
  renderDeviceInspector(component);

  ui.componentAspect.min = String(minAspect);
  ui.componentAspect.max = String(Math.max(3, Math.ceil(aspect * 20) / 20));
  ui.componentAspect.value = String(aspect);
  ui.componentAspectValue.textContent = `Aspect: ${aspect.toFixed(2)} min ${minAspect.toFixed(2)}`;
  updateColorInputs(colorToHex(color));
  ui.restorePlacement.disabled = !component.parentId;
  ui.restoreChildrenLayout.disabled = component.childIds.length === 0;
  ui.restoreTypeStyle.disabled = !app.savedLayout;
}

function renderDeviceInspector(component) {
  const state = app.componentStates.get(component.id);
  const supported = CircuitDeviceView.supports(component);
  setSectionVisible(ui.deviceSection, supported);
  if (!supported) return;
  ui.deviceSummary.textContent = CircuitDeviceView.summary(state);
  const context = ui.devicePreview.getContext('2d');
  context.clearRect(0,0,ui.devicePreview.width,ui.devicePreview.height);
  CircuitDeviceView.draw(context,{x:0,y:0,w:ui.devicePreview.width,h:ui.devicePreview.height},state);
}

function renderMemoryInspector(component) {
  const state = app.componentStates.get(component.id);
  const supported = Boolean(state?.supported && state.capacityBytes != null);
  setSectionVisible(ui.memorySection, supported);
  if (!supported) return;
  const hex = value => value == null ? "—" : `0x${value.toString(16).toUpperCase().padStart(8, "0")}`;
  const rows = [["Capacity", `${state.capacityWords} × ${state.wordBits} bits (${state.capacityBytes} bytes)`],
    ["Role", state.memoryRole], ["Active address", hex(state.activeAddress)]];
  if (state.transaction) {
    const tx = state.transaction;
    rows.push(["Transaction", [tx.operation, tx.phase].filter(Boolean).join(" · ")],
      ["Context", tx.source === "accepted" ? `Accepted at t=${tx.acceptedTime}` : tx.source],
      ["Write data", tx.writeData || "—"], ["Byte mask", tx.writeMask || "—"],
      ["Response status", tx.status || "—"]);
  }
  if (state.deviceActivity) {
    const activity = state.deviceActivity;
    rows.push(["Device phase", activity.phase], ["Maintenance", activity.maintenance ? "refresh" : "none"]);
    for (const [name, bits] of Object.entries(activity.signals || {})) rows.push([name, bits]);
  }
  setInfoRows(ui.memoryDetails, rows);
  if (document.activeElement !== ui.memoryAddress) ui.memoryAddress.value = hex(state.pageAddress);
  ui.memoryAddress.setCustomValidity("");
  ui.memoryPagePrev.disabled = !state.hasPreviousPage;
  ui.memoryPageNext.disabled = !state.hasNextPage;
  ui.memoryFollow.setAttribute("aria-pressed", String(app.memoryFollowing.get(component.id) !== false && !state.manualPage));
  const end = state.pageAddress + state.pageWords * state.wordBits / 8 - 1;
  ui.memoryPageSummary.textContent = `${hex(state.pageAddress)}–${hex(end)} · ${state.pageWords} words`
    + (state.touchedWordsTruncated && !state.manualPage ? " · sparse list limited to 256; use address pages for all contents" : "");
}

async function setMemoryPage(componentId, address) {
  if (address == null) {
    app.memoryPages.delete(componentId);
    app.memoryFollowing.set(componentId, true);
  } else {
    app.memoryPages.set(componentId, address);
    app.memoryFollowing.set(componentId, false);
  }
  app.memoryScrollOffsets.set(componentId, 0);
  await setStateIndex(app.currentIndex);
}

ui.memoryAddressForm.addEventListener("submit", event => {
  event.preventDefault();
  const component = selectedComponent(), state = app.componentStates.get(component?.id);
  if (!state?.supported) return;
  try {
    const address = window.CircuitMemoryView.parseAddress(ui.memoryAddress.value, state.capacityBytes);
    setMemoryPage(component.id, address).catch(showError);
  } catch (error) {
    ui.memoryAddress.setCustomValidity(error.message);
    ui.memoryAddress.reportValidity();
  }
});
ui.memoryAddress.addEventListener("input", () => ui.memoryAddress.setCustomValidity(""));
for (const [button, direction] of [[ui.memoryPagePrev, -1], [ui.memoryPageNext, 1]])
  button.addEventListener("click", () => {
    const component = selectedComponent(), state = app.componentStates.get(component?.id);
    if (!state?.supported) return;
    const next = clamp(state.pageAddress + direction * state.pageSize * state.wordBits / 8, 0, state.capacityBytes - state.wordBits / 8);
    setMemoryPage(component.id, next).catch(showError);
  });
ui.memoryFollow.addEventListener("click", () => {
  const component = selectedComponent();
  if (component) setMemoryPage(component.id, null).catch(showError);
});

function showPinInspector(pin) {
  setSectionVisible(ui.deviceSection, false);
  setSectionVisible(ui.memorySection, false);
  const component = app.components.get(pin.componentId);
  const sourceWires = pin.sourceWireIds || [];
  const sinkWires = pin.sinkWireIds || [];

  setInspectorHeader(
    pinLabel(pin),
    `${pin.type} pin | value ${pinValue(pin)}`,
    pinPath(pin),
  );
  setSectionVisible(ui.selectionInfoSection, true);
  setSectionVisible(ui.componentPinsSection, false);
  setSectionVisible(ui.typeStyleSection, false);
  setSectionVisible(ui.layoutSection, false);
  setInfoRows(ui.selectionInfo, [
    ["Value", pinValue(pin)],
    ["Width", pin.width],
    ["Direction", pin.type],
    ["Component", component ? componentPath(component) : pin.componentId],
    ["Source wires", sourceWires.length ? sourceWires.join("\n") : "-"],
    ["Sink wires", sinkWires.length ? sinkWires.join("\n") : "-"],
  ]);
}

function showWireInspector(wire) {
  setSectionVisible(ui.deviceSection, false);
  setSectionVisible(ui.memorySection, false);
  const endpoints = wireEndpointSummary(wire);
  const owner = app.components.get(wire.ownerId);

  setInspectorHeader(
    wire.name,
    `wire | value ${wireValue(wire)}`,
    wirePath(wire),
  );
  setSectionVisible(ui.selectionInfoSection, true);
  setSectionVisible(ui.componentPinsSection, false);
  setSectionVisible(ui.typeStyleSection, false);
  setSectionVisible(ui.layoutSection, false);
  setInfoRows(ui.selectionInfo, [
    ["Value", wireValue(wire)],
    ["Width", wire.width],
    ["Owner", owner ? componentPath(owner) : wire.ownerId],
    ["Source", endpoints.source],
    ["Sinks", endpoints.sinks],
  ]);
}

function setInspectorVisible(visible) {
  ui.inspector.classList.toggle("hidden", !visible);
  ui.inspectorToggle.setAttribute("aria-pressed", String(visible));
  ui.inspectorToggle.setAttribute("aria-expanded", String(visible));
}

function updateInspector() {
  ui.inspectorToggle.disabled = !app.rootId;
  if (!app.selection || !app.inspectorOpen) {
    setInspectorVisible(false);
    return;
  }

  const component = selectedComponent();
  const pin = selectedPin();
  const wire = selectedWire();
  if (component) showComponentInspector(component);
  else if (pin) showPinInspector(pin);
  else if (wire) showWireInspector(wire);
  else {
    app.selection = null;
    rebuildSelectionPath();
    setInspectorVisible(false);
    return;
  }
  setInspectorVisible(true);
}

function markStyleChanged() {
  app.geometryDirty = true;
  markLayoutDirty();
}

function applyAspectFromInspector() {
  const component = selectedComponent();
  if (!component) return;
  const value = Math.max(minAspectFor(component), Number(ui.componentAspect.value));
  if (!Number.isFinite(value) || value <= 0) return;
  const layoutKey = componentLayoutKey(component);
  const entry = typeLayoutEntryFor(layoutKey);
  if (Number(entry.aspect_ratio) === value) return;
  beginLayoutTransaction(`type-style:${layoutKey}`);
  entry.aspect_ratio = value;
  ui.componentAspect.value = String(value);
  ui.componentAspectValue.textContent = `Aspect: ${value.toFixed(2)} min ${minAspectFor(component).toFixed(2)}`;
  markStyleChanged();
}

function applyColorValue(hex) {
  const component = selectedComponent();
  if (!component) return;
  const normalizedHex = normalizeHexColor(hex);
  const rgb = hexToRgb(normalizedHex);
  if (!rgb) return;
  const layoutKey = componentLayoutKey(component);
  const entry = typeLayoutEntryFor(layoutKey);
  const previousColor = entry.color || component.baseColor || component.color || DEFAULT_COLOR;
  const alpha = clamp(Math.round(Number(previousColor[3] ?? DEFAULT_COLOR[3] ?? 255)), 0, 255);
  const nextColor = [...rgb, alpha];
  if (layoutEquals(entry.color, nextColor)) return;
  beginLayoutTransaction(`type-style:${layoutKey}`);
  entry.color = nextColor;
  updateColorInputs(colorToHex(entry.color));
  markStyleChanged();
}

function applyColorFromInspector() {
  applyColorValue(ui.componentColor.value);
}

function applyColorCodeFromInspector() {
  const value = ui.componentColorCode.value.trim();
  const normalizedHex = normalizeHexColor(value);
  if (!normalizedHex) {
    ui.componentColorCode.classList.toggle("invalid", value.length > 0);
    return;
  }
  applyColorValue(normalizedHex);
}

async function fetchDefaultPlacements(parent, childName = null) {
  const body = {
    session: app.sessionId,
    scenario: app.scenario,
    parentId: parent.id,
    layout: app.layout,
  };
  if (childName) body.childName = childName;
  const response = await visualizerRequest(apiUrl("api/layout/defaults"), {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body),
  });
  if (!response.ok) throw new Error(await response.text());
  return response.json();
}

function applyPlacements(parent, placements) {
  for (const childId of parent.childIds) {
    const child = app.components.get(childId);
    if (!child || !placements[child.name]) continue;
    const entry = childEntryFor(parent, child);
    entry.rel_pos = cloneJson(placements[child.name].rel_pos);
    entry.rel_width = placements[child.name].rel_width;
  }
  app.geometryDirty = true;
  markLayoutDirty();
  updateInspector();
}

async function restoreSelectedPlacement() {
  const component = selectedComponent();
  if (!component || !component.parentId) return;
  const parent = app.components.get(component.parentId);
  if (!parent) return;
  const payload = await fetchDefaultPlacements(parent, component.name);
  recordLayoutChange("Placement restored", () => applyPlacements(parent, payload.placements || {}));
  ui.saveStatus.textContent = "Placement restored";
}

async function restoreSelectedChildrenLayout() {
  const component = selectedComponent();
  if (!component || component.childIds.length === 0) return;
  const payload = await fetchDefaultPlacements(component);
  recordLayoutChange("Children restored", () => applyPlacements(component, payload.placements || {}));
  ui.saveStatus.textContent = "Children restored";
}

function restoreSelectedTypeStyle() {
  const component = selectedComponent();
  if (!component || !app.savedLayout) return;
  recordLayoutChange("Type style restored", () => {
    const layoutKey = componentLayoutKey(component);
    const current = typeLayoutEntryFor(layoutKey);
    const saved = (app.savedLayout.type_layouts && app.savedLayout.type_layouts[layoutKey]) || {};
    if ("aspect_ratio" in saved) current.aspect_ratio = aspectFor(component, saved.aspect_ratio, 1);
    else current.aspect_ratio = aspectFor(component, component.baseAspectRatio ?? component.aspectRatio, 1);
    if ("color" in saved) current.color = cloneJson(saved.color);
    else current.color = cloneJson(component.baseColor || component.color || DEFAULT_COLOR);
    markStyleChanged();
    updateInspector();
  });
  ui.saveStatus.textContent = "Type style restored";
}

function markLayoutDirty() {
  app.layoutDirty = true;
  ui.saveStatus.textContent = "Unsaved layout";
  updateLayoutControls();
  requestRender();
}

function moveComponent(component, worldPos) {
  if (component.parentId) {
    const parent = app.components.get(component.parentId);
    const safe = contentRect(parent);
    const qMargin = component.rect.w * component.boundaryRatio;
    let x = worldPos.x;
    let y = worldPos.y;
    const minX = safe.x + qMargin;
    const maxX = safe.x + safe.w - component.rect.w - qMargin;
    const minY = safe.y;
    const maxY = safe.y + safe.h - component.rect.h;
    x = minX > maxX ? (minX + maxX) / 2 : Math.max(minX, Math.min(x, maxX));
    y = Math.max(minY, Math.min(y, maxY));

    const entry = childEntryFor(parent, component);
    entry.rel_pos = [(x - parent.rect.x) / parent.rect.w, (y - parent.rect.y) / parent.rect.h];
    entry.rel_width = component.rect.w / parent.rect.w;
  } else {
    return;
  }
  app.geometryDirty = true;
  markLayoutDirty();
}

function resizeComponent(component, mode, world) {
  if (!component.parentId) return;
  const parent = app.components.get(component.parentId);
  const safe = contentRect(parent);
  const old = { ...component.rect };
  let width = old.w;
  let left = old.x;
  let top = old.y;

  if (mode === "right") width = Math.max(0, world.x - old.x);
  if (mode === "left") {
    width = Math.max(0, old.x + old.w - world.x);
    left = old.x + old.w - width;
  }
  if (mode === "bottom") width = Math.max(0, (world.y - old.y) / component.aspectRatio);
  if (mode === "top") {
    width = Math.max(0, (old.y + old.h - world.y) / component.aspectRatio);
    top = old.y + old.h - width * component.aspectRatio;
  }

  const height = width * component.aspectRatio;
  const margin = width * component.boundaryRatio;
  left = Math.max(safe.x + margin, Math.min(left, safe.x + safe.w - width - margin));
  top = Math.max(safe.y, Math.min(top, safe.y + safe.h - height));

  const entry = childEntryFor(parent, component);
  entry.rel_pos = [(left - parent.rect.x) / parent.rect.w, (top - parent.rect.y) / parent.rect.h];
  entry.rel_width = width / parent.rect.w;
  app.geometryDirty = true;
  markLayoutDirty();
}

function pointerPosition(event) {
  const rect = canvas.getBoundingClientRect();
  return { x: event.clientX - rect.left, y: event.clientY - rect.top };
}

canvas.addEventListener("pointerdown", (event) => {
  app.cameraAnimation = null;
  canvas.setPointerCapture(event.pointerId);
  const screen = pointerPosition(event);
  updateHover(screen);
  const scrollControl = hitMemoryScrollControl(screen);
  if (scrollControl) {
    event.preventDefault();
    applyMemoryScrollControl(scrollControl);
    updateHover(screen);
    return;
  }
  const world = screenToWorld(screen);

  if (app.hover && app.hover.type === "component") {
    const component = app.components.get(app.hover.id);
    setSelectedComponent(component.id);
    const border = hoveredBorder(component, world);
    if (border) {
      if (component.parentId) beginLayoutTransaction(`resize:${component.id}`);
      app.interaction = { type: "resize", componentId: component.id, mode: border };
    } else {
      if (component.parentId) beginLayoutTransaction(`drag:${component.id}`);
      app.interaction = {
        type: "drag",
        componentId: component.id,
        offset: { x: world.x - component.rect.x, y: world.y - component.rect.y },
      };
      canvas.style.cursor = "grabbing";
    }
  } else if (app.hover && (app.hover.type === "pin" || app.hover.type === "wire")) {
    setSelection(app.hover.type, app.hover.id);
  } else {
    setSelectedComponent(null);
    app.interaction = { type: "pan", last: screen };
    canvas.style.cursor = "grabbing";
  }
});

canvas.addEventListener("pointermove", (event) => {
  const screen = pointerPosition(event);
  const world = screenToWorld(screen);
  if (!app.interaction) {
    updateHover(screen);
    return;
  }

  if (app.interaction.type === "pan") {
    const delta = { x: screen.x - app.interaction.last.x, y: screen.y - app.interaction.last.y };
    app.camera.offset.x -= delta.x / app.camera.zoom;
    app.camera.offset.y -= delta.y / app.camera.zoom;
    app.interaction.last = screen;
    requestRender();
  } else if (app.interaction.type === "drag") {
    const component = app.components.get(app.interaction.componentId);
    moveComponent(component, { x: world.x - app.interaction.offset.x, y: world.y - app.interaction.offset.y });
  } else if (app.interaction.type === "resize") {
    const component = app.components.get(app.interaction.componentId);
    resizeComponent(component, app.interaction.mode, world);
  }
});

function endInteraction(event) {
  if (event.pointerId != null && canvas.hasPointerCapture(event.pointerId)) {
    canvas.releasePointerCapture(event.pointerId);
  }
  const interaction = app.interaction;
  if (interaction && (interaction.type === "drag" || interaction.type === "resize")) {
    commitLayoutTransaction();
  }
  app.interaction = null;
  canvas.style.cursor = "default";
  tooltip.style.display = "none";
}

canvas.addEventListener("pointerup", endInteraction);
canvas.addEventListener("pointercancel", endInteraction);

canvas.addEventListener("wheel", (event) => {
  event.preventDefault();
  zoomAtPoint(event.deltaY < 0 ? 1.1 : 0.9, pointerPosition(event));
}, { passive: false });

function frameRoot({ animate = false } = {}) {
  if (!animate) app.cameraAnimation = null;
  resizeCanvas();
  if (app.geometryDirty) computeGeometry();
  const root = app.components.get(app.rootId);
  if (!root || !root.rect) return;
  const viewport = cameraSafeViewport();
  const screenCenter = viewportCenter(viewport);
  const focusRect = componentFocusRect(root);
  const targetZoom = fitZoomForRect(focusRect, viewport);
  const worldCenter = viewportCenter(focusRect);
  if (animate) {
    animateCameraTo(targetZoom, worldCenter, screenCenter);
    return;
  }
  app.camera.zoom = targetZoom;
  app.camera.offset.x = worldCenter.x - screenCenter.x / app.camera.zoom;
  app.camera.offset.y = worldCenter.y - screenCenter.y / app.camera.zoom;
  requestRender();
}

function elementRectInCanvas(element, canvasRect) {
  if (!element || element.classList.contains("hidden")) return null;
  const rect = element.getBoundingClientRect();
  return {
    left: rect.left - canvasRect.left,
    top: rect.top - canvasRect.top,
    right: rect.right - canvasRect.left,
    bottom: rect.bottom - canvasRect.top,
  };
}

function rangesOverlap(startA, endA, startB, endB) {
  return endA > startB && endB > startA;
}

function cameraSafeViewport() {
  const canvasRect = canvas.getBoundingClientRect();
  let left = 0;
  let top = 0;
  let right = app.width;
  let bottom = app.height;

  const topbar = elementRectInCanvas(ui.topbar, canvasRect);
  if (
    topbar
    && rangesOverlap(topbar.left, topbar.right, left, right)
    && topbar.top <= top
  ) {
    top = Math.max(top, topbar.bottom);
  }

  const viewbar = elementRectInCanvas(ui.viewbar, canvasRect);
  if (
    viewbar
    && rangesOverlap(viewbar.left, viewbar.right, left, right)
    && viewbar.top > (top + bottom) / 2
    && viewbar.top < bottom
  ) {
    bottom = Math.min(bottom, viewbar.top);
  }

  const explorer = document.body.classList.contains("explorer-open")
    ? elementRectInCanvas(ui.explorerPanel, canvasRect)
    : null;
  if (
    explorer
    && rangesOverlap(explorer.top, explorer.bottom, top, bottom)
    && explorer.left <= left
    && explorer.right > left
  ) {
    left = Math.min(right, explorer.right);
  }

  const inspector = elementRectInCanvas(ui.inspector, canvasRect);
  if (
    inspector
    && rangesOverlap(inspector.top, inspector.bottom, top, bottom)
    && inspector.right > right - 80
    && inspector.left < right
  ) {
    right = Math.max(left, inspector.left);
  }

  const availableWidth = Math.max(1, right - left);
  const availableHeight = Math.max(1, bottom - top);
  const padding = Math.min(
    FOCUS_PADDING_PX,
    Math.max(0, (availableWidth - 1) / 4),
    Math.max(0, (availableHeight - 1) / 4),
  );
  return {
    x: left + padding,
    y: top + padding,
    w: Math.max(1, availableWidth - padding * 2),
    h: Math.max(1, availableHeight - padding * 2),
  };
}

function viewportCenter(viewport) {
  return {
    x: viewport.x + viewport.w / 2,
    y: viewport.y + viewport.h / 2,
  };
}

function fitZoomForRect(rect, viewport) {
  const width = Math.abs(Number(rect.w));
  const height = Math.abs(Number(rect.h));
  if (
    !Number.isFinite(width)
    || !Number.isFinite(height)
    || width <= 0
    || height <= 0
  ) {
    return 1;
  }
  const zoom = Math.min(
    viewport.w / width,
    viewport.h / height,
  );
  return Number.isFinite(zoom) && zoom > 0
    ? zoom
    : 1;
}

function componentFocusRect(component) {
  let bounds = { ...component.rect };
  let pinComponent = component;
  const inputCount = Math.max(component.inputPinCount || 0, component.inputPins.length);
  const outputCount = Math.max(component.outputPinCount || 0, component.outputPins.length);
  if (inputCount > component.inputPins.length || outputCount > component.outputPins.length) {
    // Progressive topology can reveal pins after focusing a deep component.
    // Fit their final geometry now using the same layout routine, without
    // adding placeholder pins to the simulation or visual component model.
    pinComponent = {
      ...component,
      inputPins: Array.from({ length: inputCount }, () => ({})),
      outputPins: Array.from({ length: outputCount }, () => ({})),
    };
    layoutPins(pinComponent);
  }
  for (const pin of [...pinComponent.inputPins, ...pinComponent.outputPins]) {
    if (pin.rect) bounds = unionRect(bounds, pin.rect);
    if (pin.outerStub && pin.outerStub.length) {
      bounds = unionRect(bounds, pointsBBox(pin.outerStub));
    }
  }
  return bounds;
}

function easeInOutCubic(value) {
  return value < 0.5
    ? 4 * value * value * value
    : 1 - ((-2 * value + 2) ** 3) / 2;
}

function updateCameraAnimation(now) {
  const animation = app.cameraAnimation;
  if (!animation) return;
  const progress = clamp(
    (now - animation.startedAt) / animation.duration,
    0,
    1,
  );
  // Ease-out keeps continuous wheel input responsive when it retargets the
  // animation; focus/reset retain the existing ease-in/out movement.
  const eased = animation.kind === "zoom"
    ? 1 - (1 - progress) ** 3
    : easeInOutCubic(progress);
  const logZoom =
    animation.from.logZoom
    + (animation.to.logZoom - animation.from.logZoom) * eased;
  const worldCenter = {
    x:
      animation.from.worldX
      + (animation.to.worldX - animation.from.worldX) * eased,
    y:
      animation.from.worldY
      + (animation.to.worldY - animation.from.worldY) * eased,
  };
  app.camera.zoom = Math.exp(logZoom);
  app.camera.offset.x =
    worldCenter.x - animation.screenCenter.x / app.camera.zoom;
  app.camera.offset.y =
    worldCenter.y - animation.screenCenter.y / app.camera.zoom;
  if (progress >= 1) app.cameraAnimation = null;
}

function animateCameraTo(targetZoom, center, targetScreenCenter, kind = "focus") {
  const now = performance.now();
  const fromScreen = worldToScreen(center);
  const fromWorldCenter = screenToWorld(targetScreenCenter);
  const travel = Math.hypot(
    targetScreenCenter.x - fromScreen.x,
    targetScreenCenter.y - fromScreen.y,
  );
  const zoomStops = Math.abs(
    Math.log2(targetZoom / app.camera.zoom),
  );
  const duration = kind === "zoom" ? 180 : clamp(
    280 + travel * 0.12 + zoomStops * 70,
    FOCUS_ANIMATION_MIN_MS,
    FOCUS_ANIMATION_MAX_MS,
  );
  app.cameraAnimation = {
    startedAt: now,
    kind,
    duration,
    screenCenter: targetScreenCenter,
    from: {
      worldX: fromWorldCenter.x,
      worldY: fromWorldCenter.y,
      logZoom: Math.log(app.camera.zoom),
    },
    to: {
      worldX: center.x,
      worldY: center.y,
      logZoom: Math.log(targetZoom),
    },
  };
  requestRender();
}

function closestExistingComponent(componentId) {
  let path = componentId;
  while (path) {
    const component = app.components.get(path);
    if (component) return component;
    const separator = path.lastIndexOf(".");
    path = separator >= 0 ? path.slice(0, separator) : "";
  }
  return null;
}

function smoothlyFocusComponent(componentId) {
  resizeCanvas();
  if (app.geometryDirty) computeGeometry();
  let component = closestExistingComponent(componentId);
  if (deviceViewsEnabled()) component = outermostAbstraction(component) || component;
  if (!component || !component.rect) return;
  setSelectedComponent(component.id);
  const viewport = cameraSafeViewport();
  const focusRect = componentFocusRect(component);
  // Both the center and zoom must use the same unobstructed rectangle.
  animateCameraTo(fitZoomForRect(focusRect, viewport),
    viewportCenter(focusRect), viewportCenter(viewport));
}

function setPlaying(value) {
  app.playing = value;
  ui.playPause.textContent = value ? "Pause" : "Play";
  ui.playPause.classList.toggle("playing", value);
  app.lastPlaybackTick = performance.now();
  requestRender();
}

function checkpointForIndex(index) {
  return app.checkpoints.find((checkpoint) => checkpoint.index === index) || null;
}

function updateCheckpointControls() {
  if (game) {
    ui.checkpointBack.disabled = app.requestedIndex === 0 && game.frame === 0;
    ui.checkpointForward.disabled = game.frame >= game.frames.length - 1;
    ui.checkpointBack.title = "Previous frame";
    ui.checkpointForward.title = "Next frame";
    ui.stepForward.disabled = Boolean(game.ended) && app.requestedIndex >= app.timestampCount - 1;
    // Before the first kept event there is nothing simulated: the frame's
    // save is where it starts (or older history was dropped).
    ui.stepBack.disabled = app.requestedIndex === 0;
    ui.stepBack.title = app.requestedIndex === 0
      ? "Nothing earlier is simulated here; |◀ goes to the previous frame" : "Step backward";
    return;
  }
  const previous = app.checkpoints.some((checkpoint) => checkpoint.index < app.requestedIndex);
  const next = app.checkpoints.some((checkpoint) => checkpoint.index > app.requestedIndex);
  ui.checkpointBack.disabled = !previous;
  ui.checkpointForward.disabled = !next;
}

// The styled slider hides the browser's own datalist ticks, so checkpoints are
// drawn as small marks under the track.
function renderCheckpointMarks() {
  ui.checkpointMarks.innerHTML = "";
  ui.checkpointTicks.innerHTML = "";
  const max = Number(ui.slider.max) || 0;
  for (const checkpoint of app.checkpoints) {
    const option = document.createElement("option");
    option.value = String(checkpoint.index);
    option.label = checkpoint.label;
    option.title = checkpoint.detail || checkpoint.label;
    ui.checkpointMarks.appendChild(option);
    if (max > 0) {
      const tick = document.createElement("span");
      tick.style.setProperty("--at", String(checkpoint.index / max));
      ui.checkpointTicks.appendChild(tick);
    }
  }
  syncSliderFill();
  updateCheckpointControls();
}

function syncSliderFill() {
  const max = Number(ui.slider.max) || 0;
  ui.slider.style.setProperty("--frac", String(max > 0 ? Number(ui.slider.value) / max : 0));
}

// Picoseconds, exact: the largest unit the value reaches (ms, µs, ns, ps)
// with every digit down to the picosecond, in groups of three, so that
// neighbouring events (often a few ps apart) never read the same.
function formatPicoseconds(ps) {
  const units = [[1000000000n, "ms", 9], [1000000n, "µs", 6], [1000n, "ns", 3]];
  const [scale, unit, digits] = units.find(([scale]) => ps >= scale) || [1n, "ps", 0];
  const whole = (ps / scale).toLocaleString();
  if (!digits) return `${whole} ${unit}`;
  const fraction = (ps % scale).toString().padStart(digits, "0").replace(/(\d{3})(?=\d)/g, "$1\u2009");
  return `${whole}.${fraction} ${unit}`;
}

// Simulation time as the profile defines it: exact picoseconds when its tick
// has a length, otherwise abstract ticks. Wide times arrive as decimal
// strings and are never rounded through a Number.
function formatSimulationTime(time) {
  const ticks = BigInt(String(time));
  const picoseconds = BigInt(Math.round(Number(app.timing?.tickPicoseconds || 0)));
  if (!picoseconds) return `${ticks.toLocaleString()} ticks`;
  return formatPicoseconds(ticks * picoseconds);
}

// A recorded game: the clock cycle a time falls in and how far into it.
function gameCyclePosition(time) {
  if (!game || !game.period || game.origin == null) return "";
  const t = BigInt(String(time)) - game.origin;
  if (t < 0n) return "";
  const cycle = t / game.period, into = t % game.period;
  const picoseconds = BigInt(Math.round(Number(app.timing?.tickPicoseconds || 0)));
  const offset = picoseconds ? formatPicoseconds(into * picoseconds) : `${into.toLocaleString()} ticks`;
  return ` · cycle ${cycle.toLocaleString()} + ${offset}`;
}

function setTimeLabel(state) {
  const checkpoint = checkpointForIndex(state.index);
  // A recorded game: the exact time, then the clock cycle and the mark on
  // the second line (the component counts move to its tooltip).
  if (game) {
    ui.timeLabel.textContent = `Time: ${formatSimulationTime(state.time)}`;
    ui.timeLabel.title = checkpoint ? (checkpoint.detail || checkpoint.label) : "";
    ui.statsLabel.textContent = gameCyclePosition(state.time).replace(/^ · /, "") + (checkpoint ? ` | ${checkpoint.label}` : "");
    return;
  }
  if (checkpoint) {
    ui.timeLabel.textContent = `Time: ${formatSimulationTime(state.time)} | ${checkpoint.label}`;
    ui.timeLabel.title = checkpoint.detail || checkpoint.label;
  } else {
    ui.timeLabel.textContent = `Time: ${formatSimulationTime(state.time)}`;
    ui.timeLabel.title = "";
  }
}

function isMemoryArrayType(type) {
  return /^FFMemory(8|16|32)$/.test(type)
    || /^Memory(Container|Endpoint)<(ff|sram|dram|rom|nor-flash),(8|16|32)>$/.test(type)
    || /^(SRAM|DRAM|ROM|NORFlash)<(8|16|32)>$/.test(type);
}

function statefulOverlayComponents() {
  if (deviceViewsEnabled()) {
    return app.componentOrder.filter(component => deviceViewComponent(component)
      && ["device", "register-file", "memory"].includes(canvasAbstractionKind(component)));
  }
  return app.componentOrder.filter((component) => (
    CircuitDeviceView.supports(component) || (component.fidelity === "behavioral"
    && (
      (component.visualAbstraction==='register-file' || component.registerView || component.type === "RegisterFile32x32")
      || component.visualAbstraction==='memory' || isMemoryArrayType(component.type)
    ))
  ));
}

async function refreshComponentStates(index, requestId = null) {
  const componentRequestId = ++app.componentStateRequestId;
  const components = statefulOverlayComponents();
  if (!components.length) {
    app.componentStates.clear();
    return;
  }

  const states = await Promise.all(components.map(async (component) => {
    const address = app.memoryPages.get(component.id);
    const pageQuery = address == null ? "" : `&address=${address}`;
    const response = await visualizerRequest(apiUrl(
      `api/component-state?session=${encodeURIComponent(app.sessionId)}&index=${index}&componentId=${encodeURIComponent(component.id)}${pageQuery}`,
    ));
    if (!response.ok) throw new Error(await response.text());
    return [component.id, await response.json()];
  }));

  if (componentRequestId !== app.componentStateRequestId
      || (requestId != null && requestId !== app.stateRequestId)) return;
  const activeIds = new Set(components.map((component) => component.id));
  for (const componentId of [...app.componentStates.keys()]) {
    if (activeIds.has(componentId)) app.componentStates.delete(componentId);
  }
  for (const [componentId, state] of states) {
    app.componentStates.set(componentId, state);
  }
  requestRender();
}

async function setStateIndex(index) {
  index = Math.max(0, Math.min(index, app.timestampCount - 1));
  app.requestedIndex = index;
  ui.slider.value = String(index);
  syncSliderFill();
  updateCheckpointControls();
  const requestId = ++app.stateRequestId;
  app.stateRequestInFlight = true;
  try {
    const response = await visualizerRequest(apiUrl(
      `api/state?session=${encodeURIComponent(app.sessionId)}&index=${index}`,
    ));
    if (!response.ok) throw new Error(await response.text());
    const state = await response.json();
    if (requestId !== app.stateRequestId) return;
    app.state = state;
    app.currentIndex = state.index;
    app.requestedIndex = state.index;
    ui.slider.value = String(state.index);
    syncSliderFill();
    if (game) { game.frame = gameFrameAt(state.time); updateGameStatus(); }
    setTimeLabel(state);
    updateCheckpointControls();
    requestRender();
    await refreshComponentStates(state.index, requestId);
    if (requestId !== app.stateRequestId) return;
    updateInspector();
  } finally {
    if (requestId === app.stateRequestId) app.stateRequestInFlight = false;
  }
}

function step(delta) {
  if (app.playing) setPlaying(false);
  if (game) { gameStep(delta).catch(showError); return; }
  setStateIndex(app.requestedIndex + delta).catch(showError);
}

function stepCheckpoint(delta) {
  if (app.playing) setPlaying(false);
  // A recorded game: frame to frame. Back first returns to this frame's start.
  if (game) {
    const target = delta > 0 ? game.frame + 1 : (app.requestedIndex > 0 ? game.frame : game.frame - 1);
    gameJumpFrame(target).catch(showError);
    return;
  }
  const sorted = [...app.checkpoints].sort((a, b) => a.index - b.index);
  const checkpoint = delta < 0
    ? sorted.filter((item) => item.index < app.requestedIndex).pop()
    : sorted.find((item) => item.index > app.requestedIndex);
  if (checkpoint) setStateIndex(checkpoint.index).catch(showError);
}

async function saveLayout() {
  commitLayoutTransaction();
  ui.saveStatus.textContent = "Saving...";
  const response = await visualizerRequest(apiUrl("api/layout"), {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ layout: app.layout }),
  });
  if (!response.ok) throw new Error(await response.text());
  app.savedLayout = cloneJson(app.layout);
  syncLayoutDirty("Layout saved");
  ui.saveStatus.textContent = "Layout saved";
}

function resetLayout() {
  if (!app.savedLayout) return;
  recordLayoutChange("Layout reset", () => {
    app.layout = cloneJson(app.savedLayout);
    app.settings = app.layout.default_settings || {};
    app.geometryDirty = true;
    app.hover = null;
    app.interaction = null;
    updateInspector();
  });
  ui.saveStatus.textContent = "Layout reset";
  requestRender();
}

function showError(error) {
  console.error(error);
  document.body.dataset.circuitsimStatus = "error";
  document.body.dataset.circuitsimError = String(error.message || error);
  loading.textContent = String(error.message || error);
  loading.classList.remove("hidden");
}

function nextPaint() {
  return new Promise((resolve) => {
    requestAnimationFrame(() => requestAnimationFrame(resolve));
  });
}

function baseStatsText() {
  if (!app.stats) return "";
  const topology = `${app.stats.componentCount} comps | ${app.stats.wireCount} wires | ${app.stats.pinCount} pins`;
  const metric = (name) => app.performanceMetrics.find(
    (candidate) => candidate.name === name,
  );
  const cycles = metric("cpu.hardware_cycles");
  const cpi = metric("cpu.cpi");
  if (!cycles || !cpi) return topology;
  return `${topology} | ${Number(cycles.value).toLocaleString()} cyc | CPI ${Number(cpi.value).toFixed(3)}`;
}

function performanceMetricsTitle() {
  return app.performanceMetrics.map((metric) => {
    const value = Number(metric.value);
    const formatted = Number.isInteger(value)
      ? value.toLocaleString()
      : value.toFixed(4);
    return `${metric.name}: ${formatted} ${metric.unit}`;
  }).join("\n");
}

function updateTopologyProgress() {
  const base = baseStatsText();
  const metricsTitle = performanceMetricsTitle();
  ui.statsLabel.title = metricsTitle ? `${base}\n${metricsTitle}` : base;
  if (game) return;  // its line shows the clock cycle (setTimeLabel)
  if (
    app.topologyEncoding !== "progressive-v1"
    || (
      !app.topologyRequestInFlight
      && app.pendingScopeIds.size === 0
    )
  ) {
    ui.statsLabel.textContent = base;
    return;
  }
  ui.statsLabel.textContent = `${base} | preparing visible detail`;
}

function mergeTopologyRecords(payload) {
  // Lazy scopes legitimately repeat boundary pins and wires. Accept identical
  // records, but never silently merge two different pins under the same ID.
  // Validate the entire batch before mutating the live topology.
  const incomingPins = new Map();
  for (const [stateIndex, data] of (payload.pins || []).entries()) {
    const pin = { ...data, stateIndex: data.stateIndex ?? stateIndex };
    const previous = incomingPins.get(pin.id) || app.pins.get(pin.id);
    if (previous && ["componentId", "name", "type", "width", "stateIndex"]
      .some((key) => previous[key] !== pin[key])) {
      throw new Error(`Conflicting topology pin ID: ${pin.id}`);
    }
    if (!app.components.has(pin.componentId) || !["input", "output"].includes(pin.type)) {
      throw new Error(`Invalid topology pin: ${pin.id}`);
    }
    incomingPins.set(pin.id, pin);
  }
  const incomingWires = new Map();
  for (const [stateIndex, data] of (payload.wires || []).entries()) {
    const wire = { ...data, stateIndex: data.stateIndex ?? stateIndex };
    const previous = incomingWires.get(wire.id) || app.wires.get(wire.id);
    if (previous && (["ownerId", "name", "width", "stateIndex", "sourcePinId"]
      .some((key) => previous[key] !== wire[key])
      || JSON.stringify(previous.sinkPinIds || []) !== JSON.stringify(wire.sinkPinIds || []))) {
      throw new Error(`Conflicting topology wire ID: ${wire.id}`);
    }
    const endpoints = [...(wire.sinkPinIds || [])];
    if (wire.sourcePinId != null) endpoints.push(wire.sourcePinId);
    for (const id of endpoints) {
      if (!incomingPins.has(id) && !app.pins.has(id)) {
        throw new Error(`Missing topology pin ${id} for wire ${wire.id}`);
      }
    }
    incomingWires.set(wire.id, wire);
  }
  const touchedComponents = new Set();
  const addedWires = [];

  for (const [stateIndex, data] of (payload.pins || []).entries()) {
    if (app.pins.has(data.id)) continue;
    const pin = {
      ...data,
      stateIndex: data.stateIndex ?? stateIndex,
      rect: null,
      pos: null,
      relPoints: [],
      outerStub: [],
      innerStub: [],
      sourceWireIds: [],
      sinkWireIds: [],
    };
    app.pins.set(pin.id, pin);
    app.pinOrder.push(pin);
    const component = app.components.get(pin.componentId);
    if (component) {
      if (pin.type === "input") component.inputPins.push(pin);
      else component.outputPins.push(pin);
      touchedComponents.add(component);
    }
  }

  for (const [stateIndex, data] of (payload.wires || []).entries()) {
    if (app.wires.has(data.id)) continue;
    const wire = {
      ...data,
      stateIndex: data.stateIndex ?? stateIndex,
      sourcePin: data.sourcePinId
        ? app.pins.get(data.sourcePinId)
        : null,
      sinkPins: (data.sinkPinIds || [])
        .map((id) => app.pins.get(id))
        .filter(Boolean),
      paths: [],
      branches: [],
      bbox: null,
    };
    app.wires.set(wire.id, wire);
    app.wireOrder.push(wire);
    addedWires.push(wire);
    if (!app.wiresByOwner.has(wire.ownerId)) {
      app.wiresByOwner.set(wire.ownerId, []);
    }
    app.wiresByOwner.get(wire.ownerId).push(wire);
    if (wire.sourcePin) {
      wire.sourcePin.sourceWireIds.push(wire.id);
    }
    wire.sinkPins.forEach(
      (pin) => pin.sinkWireIds.push(wire.id),
    );
  }

  if ([...touchedComponents].some((component) => component.rect)) {
    touchedComponents.forEach((component) => {
      if (component.rect) layoutPins(component);
    });
    for (const ownerId of new Set(addedWires.map((wire) => wire.ownerId))) {
      const owned = app.wiresByOwner.get(ownerId) || [];
      owned.forEach(buildWirePaths);
      separateWireTracks(owned, ownerId);
    }
    rebuildSpatialIndexes();
    if (app.selection) updateInspector();
  }
}

function visibleMissingScopeIds() {
  if (app.topologyEncoding !== "progressive-v1") return [];
  return visibleGeometryComponents()
    .filter((component) => (
      componentCanDescend(component)
      && !componentClosedByView(component)
      && !app.loadedScopeIds.has(component.id)
      && !app.pendingScopeIds.has(component.id)
    ))
    .map((component) => component.id);
}

async function loadVisibleTopologyScopes(ownerIds) {
  const sessionId = app.sessionId;
  app.topologyRequestInFlight = true;
  ownerIds.forEach((id) => app.pendingScopeIds.add(id));
  updateTopologyProgress();
  try {
    const response = await visualizerRequest(apiUrl("api/topology"), {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        session: sessionId,
        ownerIds,
      }),
    });
    if (!response.ok) throw new Error(await response.text());
    const payload = await response.json();
    if (
      payload.sessionId !== sessionId
      || app.sessionId !== sessionId
    ) {
      return;
    }
    mergeTopologyRecords(payload);
    for (const scopeId of payload.scopeIds || ownerIds) {
      app.loadedScopeIds.add(scopeId);
    }
  } finally {
    if (app.sessionId === sessionId) {
      ownerIds.forEach((id) => app.pendingScopeIds.delete(id));
      app.topologyRequestInFlight = false;
      updateTopologyProgress();
    }
  }
  if (app.sessionId !== sessionId) return;
  requestRender();
  scheduleVisibleTopology();
}

function scheduleVisibleTopology() {
  if (
    app.topologyEncoding !== "progressive-v1"
    || app.topologyRequestInFlight
    || !app.sessionId
  ) {
    return;
  }
  const ownerIds = visibleMissingScopeIds().slice(0, 512);
  if (!ownerIds.length) return;
  setTimeout(() => {
    loadVisibleTopologyScopes(ownerIds).catch(showError);
  }, 0);
}

function buildLocalModel(payload) {
  app.scenario = payload.scenario;
  const recordingStatus=document.getElementById('recording-status');
  if(recordingStatus){
    recordingStatus.classList.toggle('hidden',!payload.recording);
    recordingStatus.textContent=payload.recording
      ? `${payload.recording.guest} · ${payload.recording.capturePolicy==='all-signal-ticks'
        ? `${payload.recording.timestamps.toLocaleString()} signal ticks · ${payload.recording.checkpoints} PRESENTs`
        : `${payload.recording.checkpoints} presentation checkpoints`}` : '';
    recordingStatus.title='Saved circuit states at PRESENT; intermediate gate transitions are not retained.';
    if(payload.recording&&new URLSearchParams(window.location.search).get('saves')==='off'){
      recordingStatus.textContent+=' · frames only: this version of the simulator cannot open the recording\'s machine saves';
      recordingStatus.title='The machine has changed since this game was recorded, so its saves no longer fit. The recorded frames are shown instead.';
    }
  }
  app.recordingInfo=payload.recording||null;
  if(ui.timing)ui.timing.disabled=Boolean(payload.recording||game);
  app.timing = payload.timing || { name: "unit", tickPicoseconds: 0, available: ["unit"] };
  if (ui.timing) {
    ui.timing.value = app.timing.name;
    ui.timing.title = app.timing.description || "";
  }
  app.sessionId = payload.sessionId;
  app.profile = payload.profile || {
    editable: false,
    revision: 0,
    exactOverrides: {},
  };
  if(ui.fidelity){
    const preset=app.profile.fidelityPreset;
    ui.fidelity.disabled=Boolean(payload.recording) || !app.profile.editable;
    ui.fidelity.value=preset;
    for(const option of ui.fidelity.options){
      option.textContent=option.dataset.baseLabel || option.textContent;
      option.dataset.baseLabel=option.textContent;
      const unavailable=app.profile.unavailablePresets?.[option.value];
      option.disabled=Boolean(unavailable) && !(option.value===preset && app.profile.custom);
      option.title=unavailable || '';
      if(option.disabled)option.textContent+=' (unavailable)';
      if(option.value===preset && app.profile.custom)option.textContent+=' + overrides';
    }
    if(payload.recording && ![...ui.fidelity.options].some(o=>o.value===preset)){
      ui.fidelity.add(new Option(payload.recording.fidelityProfile || 'Recorded fidelity',preset,true,true));
    }
    // A recording: the fidelities this game was recorded in are its choices.
    const entry=(payload.recording||game)?recordingEntry(new URLSearchParams(window.location.search).get('recording')):null;
    if(entry){
      for(const option of ui.fidelity.options){
        option.textContent=option.dataset.baseLabel || option.textContent;
        option.disabled=!entry.paths[option.value];
        option.title=option.disabled?'This game is not recorded in this fidelity.':'';
        if(option.disabled)option.textContent+=' (not recorded)';
      }
      ui.fidelity.disabled=Object.keys(entry.paths).length<2;
    }
    ui.fidelity.title=entry?'Recorded in '+Object.keys(entry.paths).map(name=>name[0].toUpperCase()+name.slice(1)).join(' and ')+'; switching keeps the frame.'
      :payload.recording?'Fidelity is fixed by this recording.':('Named profile; explorer overrides are saved separately for each profile. '+Object.values(app.profile.unavailablePresets || {}).join(' '));
  }
  app.layoutKey = payload.layoutKey || payload.scenario;
  app.rootId = payload.rootId;
  app.timestamps = payload.timestamps && payload.timestamps.length ? payload.timestamps : [0];
  app.timestampCount = Number.isSafeInteger(payload.timestampCount)&&payload.timestampCount>0
    ? payload.timestampCount : app.timestamps.length;
  app.checkpoints = (payload.checkpoints || []).filter((checkpoint) => Number.isFinite(Number(checkpoint.index)));
  app.layout = payload.layout;
  normalizeLayoutPayload(payload);
  app.savedLayout = cloneJson(app.layout);
  resetLayoutHistory();
  app.settings = app.layout.default_settings || {};
  app.stats = payload.stats;
  app.performanceMetrics = payload.performanceMetrics || [];
  app.state = payload.state;
  app.currentIndex = 0;
  app.requestedIndex = 0;
  app.stateRequestInFlight = false;
  app.layoutDirty = false;
  app.selection = null;
  app.inspectorOpen = false;
  app.selectionPath = new Set();
  app.selectedComponentId = null;
  app.components = new Map();
  app.pins = new Map();
  app.wires = new Map();
  app.componentStates = new Map();
  app.memoryScrollOffsets = new Map();
  app.memoryPages = new Map();
  app.memoryFollowing = new Map();
  app.memoryScrollControls = [];
  app.componentOrder = [];
  app.pinOrder = [];
  app.wireOrder = [];
  app.wiresByOwner = new Map();
  app.topologyEncoding =
    payload.topologyEncoding || "complete-v1";
  app.loadedScopeIds = new Set(payload.loadedScopeIds || []);
  app.pendingScopeIds = new Set();
  app.topologyRequestInFlight = false;

  for (const data of payload.components) {
    const parentFromIndex = Number.isInteger(data.parentIndex)
      && data.parentIndex >= 0
      ? payload.components[data.parentIndex]
      : null;
    const component = {
      ...data,
      layoutType: data.layoutType || data.type,
      parentId: data.parentId
        || (parentFromIndex ? parentFromIndex.id : null),
      childIds: [],
      fidelity: data.fidelity || "unspecified",
      availableFidelities: data.availableFidelities || [],
      profileSelectable: Boolean(data.profileSelectable),
      profileFingerprint: data.profileFingerprint || "explicit",
      inputPins: [],
      outputPins: [],
      rect: null,
      color: data.color || DEFAULT_COLOR,
      baseAspectRatio: data.aspectRatio,
      baseColor: data.color || DEFAULT_COLOR,
    };
    app.components.set(component.id, component);
    app.componentOrder.push(component);
  }

  for (const component of app.componentOrder) {
    if (!component.parentId) continue;
    const parent = app.components.get(component.parentId);
    if (parent) parent.childIds.push(component.id);
  }

  mergeTopologyRecords(payload);

  ui.slider.min = "0";
  ui.slider.max = String(Math.max(0, app.timestampCount - 1));
  ui.slider.value = "0";
  renderCheckpointMarks();
  setTimeLabel(app.state);
  updateTopologyProgress();
  app.geometryDirty = true;
  computeGeometry();
  // A scenario switch clears the selection; hide its old inspector before
  // measuring the space available to frame the new root.
  updateInspector();
  frameRoot();
  rebuildSpatialIndexes();
  if (app.explorer) {
    app.explorer.setModel(
      app.components,
      app.rootId,
      app.profile,
    );
  }
  requestRender();
  scheduleVisibleTopology();
}

let scenarioCatalogApi, scenarioCatalogData, scenarioOptions = [];

function syncScenarioSelection(value) {
  const selected = scenarioCatalogApi.findScenario(scenarioOptions, value, scenarioCatalogData);
  if (!selected) throw new Error(`Unknown scenario '${value}'`);
  ui.scenario.value = selected.workload
    ? scenarioOptions.find(o => o.workload === selected.workload && o.core === 'single').key : selected.key;
  ui.programControls.classList.toggle('hidden', !selected.workload);
  document.body.classList.toggle('program-view', Boolean(selected.workload));
  if (selected.workload) {
    ui.programCore.value = selected.core;
    ui.programPolicy.value = selected.policy || 'not-taken';
    ui.programPolicy.disabled = selected.core !== 'advanced';
  }
  return selected.key;
}

// The published long-game recordings (site assets), as menu rows. A page
// without them (the native server) simply has no such group.
// The published long-game recordings, from the site's index of recording
// sets (Compact, and Visual once its campaign is launched). The native
// server serves no site assets, so it lists none.
const RECORDINGS_INDEX = "../assets/system/long-games/recordings.json";
const RECORDING_TITLES = {"2048": "2048", sokoban: "Sokoban", snake: "Snake", pong: "Pong",
  tetris: "Tetris", "snake-leds": "Snake with LEDs"};
// One menu row per game; each recorded fidelity (Compact, Visual) is a
// choice of the Fidelity menu while the recording is open.
let publishedRecordings = [];
async function loadPublishedRecordings() {
  const runtime = (window.CIRCUITSIM_RUNTIME || {}).mode || "http";
  if (runtime === "http") return [];
  const games = new Map();
  try {
    const index = new URL(RECORDINGS_INDEX, document.baseURI);
    const response = await fetch(index);
    if (!response.ok) return [];
    for (const set of (await response.json()).sets || []) {
      const manifest = new URL(set.manifest, index);
      const reply = await fetch(manifest);
      if (!reply.ok) continue;
      const published = await reply.json();
      const preset = published.fidelityPreset || "compact";
      for (const game of published.games || []) {
        if (game.status !== "passed" || !game.playlist) continue;
        const base = game.name.replace(/-long$/, "");
        if (!games.has(game.name)) games.set(game.name, {name: game.name, paths: {},
          title: `${RECORDING_TITLES[base] || base} · ${game.frames} frames`});
        games.get(game.name).paths[preset] = new URL(game.playlist, manifest).pathname.replace(/^.*\/assets\//, "../assets/");
      }
    }
  } catch {
    // No index (an unpublished site): no recordings in the menu.
  }
  // A game opens in Compact, like the short versions, when it has it.
  const entries = [...games.values()].map(game => ({...game, path: game.paths.compact || Object.values(game.paths)[0]}));
  publishedRecordings = entries;
  return entries;
}
function recordingEntry(path) {
  return publishedRecordings.find(entry => Object.values(entry.paths).includes(path)) || null;
}

// A long game recorded with a machine save after every frame, opened in the
// WebAssembly simulator. The page holds the whole machine restored from the
// shown frame's save, so every wire, register and memory word is there. The
// frame bar and |◀ ▶| jump between frames (restoring their saves); ▶ and
// the event bar move event by event, simulating more cycles in the page
// whenever stepping reaches the end of what has been simulated.
let game = null;
const GAME_STEP_CYCLES = 20;
async function detectGameSession() {
  const params = new URLSearchParams(window.location.search);
  const recording = params.get("recording");
  if (!recording || ((window.CIRCUITSIM_RUNTIME || {}).mode || "http") !== "wasm") return;
  // This simulator refused the recording's saves (see init): frames only.
  if (params.get("saves") === "off") return;
  try {
    const url = new URL(recording, document.baseURI);
    if (url.origin !== location.origin) return;
    const response = await fetch(url);
    if (!response.ok) return;
    const playlist = await response.json();
    if (playlist.kind !== "circuitsim-circuit-playlist" || typeof playlist.saves !== "string") return;
    const indexUrl = new URL(playlist.saves, url);
    const reply = await fetch(indexUrl);
    if (!reply.ok) return;
    const index = await reply.json();
    if (index.kind !== "circuitsim-machine-saves" || !Array.isArray(index.saves) || !index.saves.length) return;
    const frames = playlist.checkpoints;
    const frame = Math.max(0, Math.min(Number(params.get("frame") || 0) || 0, frames.length - 1));
    // The clock: a save's `settled` is the last tick before its cycle's edge.
    const period = BigInt(index.period || 0), first = index.saves[0];
    const origin = period ? BigInt(String(first.settled)) + 1n - period * BigInt(first.cycle) : null;
    game = {recording, guest: playlist.guest, frames, indexUrl, saves: index.saves, frame, period, origin,
      timing: index.timingProfile || "embedded", fidelity: index.fidelityPreset || "visual", busy: false};
    window.circuitsimGameSession = true;
    document.body.classList.add("game-session");
  } catch {
    game = null;
  }
}
function gameSaveUrl(frame) {
  const exact = game.saves.find(save => save.frame === frame + 1 && save.cycle === game.frames[frame].cycle);
  const before = game.saves.filter(save => save.cycle <= game.frames[frame].cycle);
  const save = exact || before[before.length - 1] || game.saves[0];
  return new URL(save.file, game.indexUrl).pathname;
}
// The frame the shown moment belongs to: the last PRESENT at or before it.
function gameFrameAt(time) {
  const t = BigInt(String(time));
  let frame = 0;
  for (let i = 0; i < game.frames.length; ++i) if (BigInt(String(game.frames[i].time)) <= t) frame = i;
  return frame;
}
function applyGameTimeline(timeline) {
  // An advance sends only its change: ticks dropped from the front, the
  // window's new first tick, and the new ticks at the end.
  if (!timeline.timestamps) {
    const kept = app.timestamps.slice(Number(timeline.dropped) || 0);
    timeline.timestamps = [...(timeline.front || []), ...kept, ...(timeline.added || [])];
    if (timeline.timestamps.length !== Number(timeline.timestampCount))
      throw new Error(`Event list out of step (${timeline.timestamps.length} here, ${timeline.timestampCount} in the simulator)`);
  }
  app.timestamps = timeline.timestamps && timeline.timestamps.length ? timeline.timestamps : [0];
  app.timestampCount = Number(timeline.timestampCount) || app.timestamps.length;
  app.checkpoints = (timeline.checkpoints || []).filter(checkpoint => Number.isFinite(Number(checkpoint.index)));
  game.cycle = timeline.cycle;
  game.ended = Boolean(timeline.ended);
  ui.slider.max = String(Math.max(0, app.timestampCount - 1));
  renderCheckpointMarks();
  updateGameStatus();
}
function renderFrameMarks() {
  const ticks = document.getElementById("game-frame-ticks");
  if (!ticks || ticks.childElementCount === game.frames.length) return;
  ticks.innerHTML = "";
  const last = Math.max(1, game.frames.length - 1);
  for (let i = 0; i < game.frames.length; ++i) {
    const tick = document.createElement("span");
    tick.style.setProperty("--at", String(i / last));
    tick.title = `Frame ${i + 1}`;
    ticks.appendChild(tick);
  }
}
function updateGameStatus() {
  const bar = document.getElementById("game-frames");
  document.getElementById("game-frame-row")?.classList.remove("hidden");
  renderFrameMarks();
  if (bar) {
    bar.max = String(game.frames.length - 1);
    bar.value = String(game.frame);
    bar.style.setProperty("--frac", String(game.frames.length > 1 ? game.frame / (game.frames.length - 1) : 0));
    bar.title = `Frame ${game.frame + 1} of ${game.frames.length}`;
  }
  const status = document.getElementById("recording-status");
  if (status) {
    status.classList.remove("hidden");
    status.textContent = `${game.guest} · frame ${game.frame + 1} of ${game.frames.length} · `
      + (game.ended ? `the program halted at cycle ${Number(game.cycle || 0).toLocaleString()}` : `simulated to cycle ${Number(game.cycle || 0).toLocaleString()}`);
    status.title = "The whole machine restored from the frame's save and simulated in this page: step with ▶, jump frames with ▶| or the frame bar.";
  }
}
async function gameRequest(path) {
  game.busy = true;
  const status = document.getElementById("recording-status");
  if (status) status.textContent = path.includes("advance") ? `${game.guest} · simulating ${GAME_STEP_CYCLES} more cycles…` : `${game.guest} · restoring frame ${game.frame + 1}…`;
  try {
    const response = await visualizerRequest(apiUrl(`${path}${path.includes("?") ? "&" : "?"}session=${encodeURIComponent(app.sessionId)}`));
    if (!response.ok) throw new Error(await response.text());
    applyGameTimeline(await response.json());
  } finally {
    game.busy = false;
  }
}
async function gameJumpFrame(frame) {
  if (!game || game.busy) return;
  frame = Math.max(0, Math.min(frame, game.frames.length - 1));
  game.frame = frame;
  await gameRequest(`api/game/frame?save=${encodeURIComponent(gameSaveUrl(frame))}`);
  const url = new URL(window.location);
  if (frame) url.searchParams.set("frame", String(frame)); else url.searchParams.delete("frame");
  window.history.replaceState(null, "", url);
  // The frame's first cycles at once, so its events are there to step through.
  await gameRequest(`api/game/advance?cycles=${GAME_STEP_CYCLES}`);
  await setStateIndex(0);
}
// Steps past the end of what has been simulated: simulate a few more cycles.
async function gameStep(delta) {
  if (!game || game.busy) return;
  if (delta > 0 && app.requestedIndex >= app.timestampCount - 1) {
    if (game.ended) { if (app.playing) setPlaying(false); return; }
    const at = BigInt(String(app.timestamps[app.requestedIndex]));
    await gameRequest(`api/game/advance?cycles=${GAME_STEP_CYCLES}`);
    // Dropping old history renumbers the events: the next one is found by time.
    const next = app.timestamps.findIndex(time => BigInt(String(time)) > at);
    await setStateIndex(next >= 0 ? next : app.timestampCount - 1);
    return;
  }
  await setStateIndex(app.requestedIndex + delta);
}

function openRecording(path, frame = null) {
  const url = new URL(window.location);
  url.search = "";
  url.searchParams.set("recording", path);
  if (frame) url.searchParams.set("frame", String(frame));
  window.location.assign(url);
}

function leaveRecording(scenario) {
  const url = new URL(window.location);
  url.search = "";
  url.searchParams.set("scenario", scenario);
  window.location.assign(url);
}

async function loadScenarios() {
  const response = await visualizerRequest(apiUrl("api/scenarios"));
  if (!response.ok) throw new Error(await response.text());
  const payload = await response.json();
  const params = new URLSearchParams(window.location.search);
  scenarioCatalogApi = await import('./scenario_catalog.mjs?v=2');
  scenarioCatalogData = payload.catalog;
  scenarioOptions = payload.scenarios;
  const selected = params.get("scenario") || payload.default;
  const recording = params.get("recording");
  const recordings = await loadPublishedRecordings();
  const listed = recording && Boolean(recordingEntry(recording));
  ui.scenario.innerHTML = "";
  for (const group of scenarioCatalogApi.menuOptions(scenarioOptions, payload.groups)) {
    // The open recording appears in the long-game group below instead.
    if (group.id === "recorded-games" && listed) continue;
    const element = document.createElement('optgroup');
    element.label = group.title;
    for (const scenario of group.options) {
      const option = document.createElement('option');
      option.value = scenario.key;
      option.textContent = scenario.title;
      element.appendChild(option);
    }
    ui.scenario.appendChild(element);
  }
  if (recordings.length) {
    const element = document.createElement("optgroup");
    element.label = "Computer System / Games (long versions, recorded)";
    for (const entry of recordings) element.appendChild(new Option(entry.title, "recording:" + entry.path));
    // Right after the short games, so later chapters (the AI accelerator)
    // follow the long games; before the developer circuits otherwise.
    const groups = [...ui.scenario.querySelectorAll("optgroup")];
    const games = scenarioCatalogData?.groups?.find(g => g.id === "games")?.title;
    const after = groups.find(g => g.label === games);
    const developer = groups.find(g => g.label === "Developer circuits");
    ui.scenario.insertBefore(element, after ? after.nextSibling : developer || null);
  }
  if (recording) {
    const key = syncScenarioSelection(payload.default);
    if (listed) ui.scenario.value = "recording:" + recordingEntry(recording).path;
    return key;
  }
  return syncScenarioSelection(selected);
}

async function loadCircuit(scenario) {
  document.body.dataset.circuitsimStatus = 'loading';
  loading.textContent = "Building and simulating circuit…";
  loading.classList.remove("hidden");
  setPlaying(false);
  await nextPaint();
  const query = new URLSearchParams({ scenario });
  query.set("timing", (ui.timing && ui.timing.value) || "unit");
  // The profile named in the URL, otherwise the one the scenario opens in.
  const fidelity = new URLSearchParams(window.location.search).get("fidelity") || scenarioFidelity(scenario);
  if (fidelity) {
    if (ui.fidelity) ui.fidelity.value = fidelity;
    query.set("fidelity", fidelity);
  }
  // Documentation can choose the initial core without overwriting a saved
  // explorer profile. Explicit Apply remains the only profile write.
  // A recorded game opens its machine from the shown frame's save.
  if (game && scenario === "game-replay") {
    query.set("timing", game.timing);
    query.set("fidelity", game.fidelity);
    query.set("replay", gameSaveUrl(game.frame));
    query.set("fixture", game.guest);
    query.set("cycles", "0");
  }
  const coreFidelity = new URLSearchParams(window.location.search).get("core_fidelity");
  if (coreFidelity && /^rv32i-(?:(?:five-stage|baseline)-|predict-[a-z-]+-)?program[0-9]+$/.test(scenario)) {
    query.set("core_fidelity", coreFidelity);
  }
  const response = await visualizerRequest(apiUrl(`api/circuit?${query}`));
  if (!response.ok) throw new Error(await response.text());
  loading.textContent = "Decoding circuit index…";
  await nextPaint();
  const payload = await response.json();
  loading.textContent = "Preparing circuit overview…";
  await nextPaint();
  buildLocalModel(payload);
  if (game && scenario === "game-replay") {
    app.recordingInfo = {guest: game.guest};
    updateGameStatus();
  }
  await nextPaint();
  await refreshComponentStates(app.currentIndex, app.stateRequestId);
  // A recording opened at a frame (switching fidelity keeps the frame).
  const frame = Number(new URLSearchParams(window.location.search).get("frame"));
  if (payload.recording && Number.isSafeInteger(frame) && frame > 0 && frame < app.timestampCount) await setStateIndex(frame);
  // A recorded game starts at its frame's first event, with its first cycles
  // already simulated.
  if (game && scenario === "game-replay") {
    await gameRequest(`api/game/advance?cycles=${GAME_STEP_CYCLES}`);
    await setStateIndex(0);
  }
  loading.classList.add("hidden");
  ui.saveStatus.textContent = "";
  document.body.dataset.circuitsimStatus = 'ready';
}

async function applyExplorerProfile(request) {
  if (app.layoutDirty) {
    app.explorer.updateStatus(
      "Save or reset the layout before applying fidelity changes",
      true,
    );
    return;
  }
  app.explorer.setApplying();
  loading.textContent = "Building and simulating selected circuit…";
  loading.classList.remove("hidden");
  setPlaying(false);
  try {
    await nextPaint();
    const response = await visualizerRequest(apiUrl("api/circuit/apply"), {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        scenario: app.scenario,
        revision: request.revision,
        exactOverrides: request.exactOverrides,
        timing: app.timing?.name || "unit",
        fidelity: app.profile?.fidelityPreset || scenarioFidelity(app.scenario),
      }),
    });
    if (!response.ok) throw new Error(await response.text());
    loading.textContent = "Decoding selected circuit index…";
    await nextPaint();
    const payload = await response.json();
    loading.textContent = "Preparing selected circuit overview…";
    await nextPaint();
    buildLocalModel(payload);
    await nextPaint();
    await refreshComponentStates(
      app.currentIndex,
      app.stateRequestId,
    );
    loading.classList.add("hidden");
    app.explorer.updateStatus("Profile applied and simulation complete");
    if (request.pendingFocusId) {
      smoothlyFocusComponent(request.pendingFocusId);
    }
  } catch (error) {
    loading.classList.add("hidden");
    app.explorer.updateStatus(
      String(error.message || error),
      true,
    );
  }
}

app.explorer = new window.CircuitExplorer({
  panel: ui.explorerPanel,
  viewport: ui.explorerViewport,
  spacer: ui.explorerSpacer,
  rowsLayer: ui.explorerRows,
  search: ui.explorerSearch,
  applyButton: ui.explorerApply,
  revertButton: ui.explorerRevert,
  status: ui.explorerStatus,
  toggleButton: ui.explorerToggle,
  closeButton: ui.explorerClose,
  resizer: ui.explorerResizer,
  // The plan changed: the canvas follows it for parts that exist, and the
  // explorer previews parts that exist only after Apply & Run.
  onDraftChanged: () => { requestRender(); schedulePreview(); },
  onFocus: (componentId) => {
    if (app.compactView) app.explorer.setOpen(false, { persist: false });
    smoothlyFocusComponent(componentId);
  },
  onOpenChanged: (open) => {
    if (open && app.compactView) {
      app.inspectorOpen = false;
      updateInspector();
    }
  },
  onApply: (request) => {
    applyExplorerProfile(request).catch(showError);
  },
  onViewportChanged: () => {
    resizeCanvas();
    requestRender();
    setTimeout(() => {
      resizeCanvas();
      requestRender();
    }, 180);
  },
});

compactViewport.addEventListener("change", () => {
  const compact = embeddedView || compactViewport.matches;
  if (compact === app.compactView) return;
  app.compactView = compact;
  document.body.classList.toggle("compact-view", compact);
  app.inspectorOpen = false;
  app.explorer.restorePanelState();
  updateInspector();
  resizeCanvas();
  frameRoot();
  requestRender();
});

// The fidelity profile a scenario opens in: its catalog `fidelity`. A
// recording is not a catalog scenario; it carries its own profile (null).
function scenarioFidelity(scenario) {
  if (!scenarioCatalogApi || !scenarioOptions || !scenario) return null;
  const option = scenarioCatalogApi.findScenario(scenarioOptions, scenario, scenarioCatalogData);
  return option?.fidelity ?? null;
}

function selectScenario(scenario) {
  syncScenarioSelection(scenario);
  const url = new URL(window.location);
  url.searchParams.set("scenario", scenario);
  // Another scenario opens in its own profile.
  url.searchParams.delete("fidelity");
  window.history.replaceState({}, "", url);
  loadCircuit(scenario).catch(showError);
}

ui.scenario.addEventListener("change", () => {
  if (ui.scenario.value.startsWith("recording:")) {
    openRecording(ui.scenario.value.slice("recording:".length));
    return;
  }
  const option = scenarioOptions.find(o => o.key === ui.scenario.value);
  if (new URLSearchParams(window.location.search).has("recording")) {
    leaveRecording(option.key);
    return;
  }
  const chosen = option.workload ? scenarioCatalogApi.resolveProgram(scenarioOptions,
    option.workload, ui.programCore.value, ui.programPolicy.value) : option;
  selectScenario(chosen.key);
});
// The timing profile: kept in the URL like the scenario, so a link or an
// embedded page can open a circuit under a chosen profile.
{
  const requested = new URLSearchParams(window.location.search).get("timing");
  if (requested && [...ui.timing.options].some(o => o.value === requested)) ui.timing.value = requested;
}
ui.timing.addEventListener("change", () => {
  const url = new URL(window.location);
  if (ui.timing.value === "unit") url.searchParams.delete("timing");
  else url.searchParams.set("timing", ui.timing.value);
  window.history.replaceState({}, "", url);
  const scenario=url.searchParams.get('scenario') || app.scenario;
  if (scenario) loadCircuit(scenario).catch(showError);
});
{
  const requested=new URLSearchParams(window.location.search).get('fidelity');
  if(requested && [...ui.fidelity.options].some(o=>o.value===requested))ui.fidelity.value=requested;
}
ui.fidelity.addEventListener('change',()=>{
  // A recording: open the same game recorded in the chosen fidelity, at the
  // same frame.
  const recorded=recordingEntry(new URLSearchParams(window.location.search).get('recording'));
  if(recorded){
    const path=recorded.paths[ui.fidelity.value];
    if(path)openRecording(path,game?game.frame:app.currentIndex);
    return;
  }
  const url=new URL(window.location);
  const scenarioKey=url.searchParams.get('scenario') || app.scenario;
  if(scenarioKey && ui.fidelity.value===scenarioFidelity(scenarioKey))url.searchParams.delete('fidelity');
  else url.searchParams.set('fidelity',ui.fidelity.value);
  url.searchParams.delete('core_fidelity');
  window.history.replaceState({},'',url);
  const scenario=url.searchParams.get('scenario') || app.scenario;
  if(scenario)loadCircuit(scenario).catch(showError);
});
for (const control of [ui.programCore, ui.programPolicy]) control.addEventListener('change', () => {
  const option = scenarioOptions.find(o => o.key === ui.scenario.value);
  const chosen = scenarioCatalogApi.resolveProgram(scenarioOptions, option.workload,
    ui.programCore.value, ui.programPolicy.value);
  selectScenario(chosen.key);
});
ui.playPause.addEventListener("click", () => setPlaying(!app.playing));
ui.checkpointBack.addEventListener("click", () => stepCheckpoint(-1));
ui.stepBack.addEventListener("click", () => step(-1));
ui.stepForward.addEventListener("click", () => step(1));
ui.checkpointForward.addEventListener("click", () => stepCheckpoint(1));
ui.resetSim.addEventListener("click", () => {
  if (app.playing) setPlaying(false);
  if (game) { gameJumpFrame(0).catch(showError); return; }
  setStateIndex(0).catch(showError);
});
document.getElementById("game-frames")?.addEventListener("change", (event) => {
  if (app.playing) setPlaying(false);
  gameJumpFrame(Number(event.target.value)).catch(showError);
});
ui.slider.addEventListener("input", () => {
  if (app.playing) setPlaying(false);
  setStateIndex(Number(ui.slider.value)).catch(showError);
});
ui.resetView.title = "Fit circuit to view";
ui.resetView.addEventListener("click", () => frameRoot({ animate: true }));
ui.deviceViews.addEventListener("click", () => toggleDeviceViews().catch(showError));
ui.zoomOut.addEventListener("click", () => zoomAtPoint(0.8, viewportCenter(cameraSafeViewport())));
ui.zoomIn.addEventListener("click", () => zoomAtPoint(1.25, viewportCenter(cameraSafeViewport())));
ui.undoLayout.addEventListener("click", undoLayoutChange);
ui.redoLayout.addEventListener("click", redoLayoutChange);
ui.resetLayout.addEventListener("click", resetLayout);
ui.saveLayout.addEventListener("click", () => saveLayout().catch(showError));
ui.inspectorToggle.addEventListener("click", () => {
  app.inspectorOpen = ui.inspector.classList.contains("hidden");
  if (app.inspectorOpen) {
    if (app.compactView) app.explorer.setOpen(false, { persist: false });
    if (!app.selection && app.rootId) setSelectedComponent(app.rootId);
  }
  updateInspector();
  requestRender();
});
ui.inspectorClose.addEventListener("click", () => {
  app.inspectorOpen = false;
  if (!app.compactView) setSelectedComponent(null);
  updateInspector();
  requestRender();
});
ui.componentAspect.addEventListener("input", applyAspectFromInspector);
ui.componentAspect.addEventListener("change", () => commitLayoutTransaction());
ui.componentColor.addEventListener("input", applyColorFromInspector);
ui.componentColor.addEventListener("change", () => commitLayoutTransaction());
ui.componentColorCode.addEventListener("input", applyColorCodeFromInspector);
ui.componentColorCode.addEventListener("change", () => commitLayoutTransaction());
ui.componentColorCode.addEventListener("blur", () => commitLayoutTransaction());
ui.restoreTypeStyle.addEventListener("click", restoreSelectedTypeStyle);
ui.restorePlacement.addEventListener("click", () => restoreSelectedPlacement().catch(showError));
ui.restoreChildrenLayout.addEventListener("click", () => restoreSelectedChildrenLayout().catch(showError));


document.addEventListener("keydown", (event) => {
  const tag = document.activeElement ? document.activeElement.tagName : "";
  if (tag === "INPUT" || tag === "SELECT") return;
  if ((event.ctrlKey || event.metaKey) && event.code === "KeyZ") {
    event.preventDefault();
    if (event.shiftKey) redoLayoutChange();
    else undoLayoutChange();
  } else if ((event.ctrlKey || event.metaKey) && event.code === "KeyY") {
    event.preventDefault();
    redoLayoutChange();
  } else if (event.code === "Space") {
    event.preventDefault();
    setPlaying(!app.playing);
  } else if (event.code === "ArrowLeft") {
    event.preventDefault();
    step(-1);
  } else if (event.code === "ArrowRight") {
    event.preventDefault();
    step(1);
  } else if ((event.ctrlKey || event.metaKey) && event.code === "KeyS") {
    event.preventDefault();
    saveLayout().catch(showError);
  }
});

window.addEventListener("resize", () => {
  resizeCanvas();
  requestRender();
});

(async function init() {
  try {
    document.body.dataset.circuitsimStatus = "loading";
    resizeCanvas();
    await detectGameSession();
    const selected = await loadScenarios();
    await loadCircuit(game ? "game-replay" : selected);
    requestRender();
    document.body.dataset.circuitsimStatus = "ready";
    document.body.dataset.circuitsimRuntime = (
      window.CIRCUITSIM_RUNTIME || {}
    ).mode || "http";
  } catch (error) {
    // The machine changed since the game was recorded and refuses its saves:
    // open the recorded frames instead of failing.
    if (game && /Saved machine state does not fit/.test(String((error && error.message) || error))) {
      const url = new URL(window.location);
      url.searchParams.set("saves", "off");
      window.location.replace(url);
      return;
    }
    showError(error);
  }
}());
