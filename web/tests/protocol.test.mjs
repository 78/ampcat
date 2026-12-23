import test from 'node:test';
import assert from 'node:assert/strict';
import { parseAsyncPacket, PKT_MAGIC_STREAM } from '../src/protocol.ts';

for (const [count, length] of [[10, 61], [50, 236], [100, 454]]) {
  test(`stream with ${count} samples accepts legacy and flagged packets`, () => {
    const base = 16 + 4 * count + Math.ceil(count / 4);
    const packet = new DataView(new ArrayBuffer(length));
    packet.setUint16(0, PKT_MAGIC_STREAM, true);
    packet.setUint16(8, count === 100 ? 10000 : 1000, true);
    packet.setUint8(15, count);
    packet.setInt32(16, -115, true);
    packet.setUint8(16 + 4 * count, 9);
    packet.setUint8(base + 1, 2);
    const parsed = parseAsyncPacket(packet).stream;
    assert.equal(parsed.samplesUa[0], -11.5);
    assert.deepEqual([...parsed.ranges.slice(0, 2)], [1, 2]);
    assert.equal(parsed.settling[9], 1);
    const prefix = n => parseAsyncPacket(new DataView(packet.buffer, 0, n)).stream;
    assert.equal(prefix(base).settling, undefined);
    assert.equal(prefix(base - 1), undefined);
    assert.equal(prefix(base + 1), undefined);
  });
}
