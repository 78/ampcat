import assert from 'node:assert/strict';
import test from 'node:test';
import { AmpCatWebUSB } from '../src/webusb.ts';
import { AMPCAT_PID, AMPCAT_VID } from '../src/protocol.ts';

function mockUsb(t) {
  const events = {};
  const dev = {
    vendorId: AMPCAT_VID, productId: AMPCAT_PID, opened: false, configuration: null,
    async open() { this.opened = true; },
    async selectConfiguration(configurationValue) { this.configuration = { configurationValue }; },
    async claimInterface() { throw new DOMException('Unable to claim interface.', 'NetworkError'); },
    releaseInterface: t.mock.fn(async () => {}),
    close: t.mock.fn(async () => { dev.opened = false; }),
    transferIn: () => new Promise(() => {}),
  };
  const usb = {
    addEventListener(name, callback) { events[name] = callback; },
    requestDevice: async () => dev,
    getDevices: async () => [dev],
  };
  const original = Object.getOwnPropertyDescriptor(navigator, 'usb');
  Object.defineProperty(navigator, 'usb', { configurable: true, value: usb });
  t.after(() => {
    if (original) Object.defineProperty(navigator, 'usb', original);
    else delete navigator.usb;
  });
  return { dev, usb, events, client: new AmpCatWebUSB() };
}

for (const source of ['manual', 'startup', 'plug-in']) {
  test(`${source}: claim failure closes our handle without releasing the owner, then retry works`, async t => {
    const { dev, client, events } = mockUsb(t);
    let attempt;
    client.onDeviceAvailable = device => { attempt = client.tryAutoReconnect(device); };
    if (source === 'plug-in') events.connect({ device: dev });
    else attempt = source === 'manual' ? client.connect() : client.tryAutoReconnect();
    await assert.rejects(attempt, err => {
      assert.match(err.message, /占用/);
      assert.match(err.message, /断开连接/);
      assert.equal(err.cause.name, 'NetworkError');
      return true;
    });
    assert.equal(client.isConnected(), false);
    assert.equal(dev.close.mock.callCount(), 1);
    assert.equal(dev.releaseInterface.mock.callCount(), 0);
    dev.claimInterface = async n => assert.equal(n, 0);
    assert.equal(await client.connect(), true);
    assert.equal(client.isConnected(), true);
    await client.disconnect();
    assert.equal(dev.releaseInterface.mock.callCount(), 1);
  });
}

test('picker cancellation and unplug during open are distinct', async t => {
  const { client, dev, usb } = mockUsb(t);
  const missing = new DOMException('Not found', 'NotFoundError');
  usb.requestDevice = async () => { throw missing; };
  assert.equal(await client.connect(), false);
  dev.open = async () => { throw missing; };
  await assert.rejects(client.tryAutoReconnect(), /设备已断开/);
  assert.equal(dev.close.mock.callCount(), 0);
});

test('access denied during open reports permissions and possible contention', async t => {
  const { client, dev } = mockUsb(t);
  dev.open = async () => { throw new DOMException('Access denied', 'SecurityError'); };
  await assert.rejects(client.connect(), /权限.*其他浏览器/);
  assert.equal(client.isConnected(), false);
});
