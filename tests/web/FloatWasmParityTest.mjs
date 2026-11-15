// Chapter 7 scenarios: the WebAssembly module against the native session probe,
// part names and pins included (a GCC/Clang difference in the order parts are
// made shows up here first). Usage: node FloatWasmParityTest.mjs <module.js> <module.wasm> <probe> [alias...]
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFile} from 'node:fs/promises';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {performance} from 'node:perf_hooks';

const [js, wasm, probe, ...only] = process.argv.slice(2);
const repo = new URL('../..', import.meta.url).pathname;
const catalog = JSON.parse(await readFile(resolve(repo, 'visualizer-v2/static/scenarios.json'), 'utf8'));
const scenarios = Object.entries(catalog.aliases)
  .filter(([test]) => catalog.components[test]?.group === 'float')
  .map(([test, aliases]) => [aliases[0], test])
  .filter(([alias]) => only.length === 0 || only.includes(alias));
assert(scenarios.length > 0, 'no float scenarios selected');
const mod = await (await import(pathToFileURL(resolve(js)))).default({wasmBinary: await readFile(wasm)});
// The native probe gets the same catalog profile the module is given below.
const native = (fidelity, ...args) => JSON.parse(execFileSync(probe, [...args, ...(fidelity ? ['--fidelity', fidelity] : [])],
  {encoding: 'utf8', maxBuffer: 256 * 1024 * 1024}));
let failures = 0;
for (const [alias, test] of scenarios) {
  const bridge = new mod.WasmVisualizer();
  try {
    const fidelity = catalog.components[test]?.fidelity;
    if (fidelity) bridge.setFidelityProfile(fidelity);
    const started = performance.now();
    const actual = JSON.parse(bridge.loadScenario(test, alias, 0));
    const ms = Math.round(performance.now() - started);
    const expected = native(fidelity, 'topology', test, alias);
    assert.deepEqual(actual.components.map(c => c.id), expected.components.map(c => c.id), `${alias}: part names`);
    assert.deepEqual(actual.pins.map(p => p.componentId + '.' + p.name), expected.pins.map(p => p.componentId + '.' + p.name), `${alias}: pins`);
    for (const field of ['rootId', 'rootType', 'profileFingerprint', 'timestamps', 'checkpoints', 'stats'])
      assert.deepEqual(actual[field], expected[field], `${alias}: ${field}`);
    // A program scenario (the machine) has checkpoints but no example table.
    const program = false;
    const rows = program ? {rows: []} : JSON.parse(bridge.exampleRowsJson());
    if (!program) assert.deepEqual(rows, native(fidelity, 'examples', test, alias), `${alias}: example rows`);
    else console.log(`${alias}: checkpoints ${actual.checkpoints.map(c => c.label).join(', ')}`);
    const last = actual.timestamps.length - 1;
    assert.deepEqual(JSON.parse(bridge.stateJson(last)), native(fidelity, 'state', test, alias, String(last)), `${alias}: final state`);
    console.log(`PASS ${alias} (${fidelity}): ${actual.stats.componentCount} parts, ${actual.checkpoints.length} checkpoints, ` +
      `${rows.rows.length} rows, final state equal; WASM load ${ms} ms`);
  } catch (error) {
    ++failures;
    console.log(`FAIL ${alias}: ${error.message.split('\n')[0]}`);
  } finally { bridge.delete(); }
}
process.exit(failures ? 1 : 0);
