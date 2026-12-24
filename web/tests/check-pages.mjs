import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const home = readFileSync(new URL('../dist/index.html', import.meta.url), 'utf8');
const monitor = readFileSync(new URL('../dist/monitor/index.html', import.meta.url), 'utf8');

// Check the deployed HTML, not just the two source templates.
assert.match(home, /id="hardware"/, 'Homepage must include the hardware showcase');
assert.match(home, /href="\/monitor\/"/, 'Homepage must link to the console');
assert.doesNotMatch(home, /id="btn-connect"/, 'The console must not replace the homepage');
assert.match(monitor, /id="btn-connect"/, 'Monitor must include the connection controls');
assert.match(monitor, /id="scope-canvas"/, 'Monitor must include the waveform display');
assert.match(monitor, /href="\/"/, 'Monitor must link back to the homepage');
