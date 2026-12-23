import test from 'node:test';
import assert from 'node:assert/strict';

import { normalizeWindowsVirtualTarget, viewerMatchTarget } from '../web/display-mode.js';

function withScreen({ width, height, dpr = 1 }, fn) {
  const prevWindow = globalThis.window;
  const prevScreen = globalThis.screen;
  const prevDoc = globalThis.document;
  globalThis.window = { devicePixelRatio: dpr, matchMedia: () => ({ matches: false }) };
  globalThis.screen = { width, height };
  globalThis.document = undefined;
  try {
    return fn();
  } finally {
    globalThis.window = prevWindow;
    globalThis.screen = prevScreen;
    globalThis.document = prevDoc;
  }
}

test('normalizeWindowsVirtualTarget keeps valid even custom sizes and clears hiDPI', () => {
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 2940, height: 1912, hiDPI: true }),
    { width: 2940, height: 1912, hiDPI: false },
  );
});

test('normalizeWindowsVirtualTarget rounds odd pixels down to even and clamps to [640x480, 8192x8192]', () => {
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 1179, height: 2556, hiDPI: false }),
    { width: 1178, height: 2556, hiDPI: false },
  );
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 500, height: 400, hiDPI: false }),
    { width: 640, height: 480, hiDPI: false },
  );
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 10000, height: 5000, hiDPI: false }),
    { width: 8192, height: 5000, hiDPI: false },
  );
});

test('normalizeWindowsVirtualTarget leaves invalid or out-of-range dimensions un-clamped', () => {
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 0, height: 0, hiDPI: false }),
    { width: 0, height: 0, hiDPI: false },
  );
  assert.deepEqual(
    normalizeWindowsVirtualTarget({ width: 40000, height: 20000, hiDPI: false }),
    { width: 40000, height: 20000, hiDPI: false },
  );
  const nanResult = normalizeWindowsVirtualTarget({ width: Number.NaN, height: 1080, hiDPI: true });
  assert.ok(Number.isNaN(nanResult.width));
  assert.equal(nanResult.height, 1080);
  assert.equal(nanResult.hiDPI, false);
});

test('viewerMatchTarget normalizes only Windows virtual displays and preserves physical Windows and macOS', () => {
  withScreen({ width: 393, height: 852, dpr: 3 }, () => {
    assert.deepEqual(
      viewerMatchTarget('windows', { virtual: true }),
      { width: 1178, height: 2556, hiDPI: false },
    );
    assert.deepEqual(
      viewerMatchTarget('windows', { virtual: false }),
      { width: 1179, height: 2556, hiDPI: false },
    );
    assert.deepEqual(
      viewerMatchTarget('macos', { virtual: false }),
      { width: 393, height: 852, hiDPI: true },
    );
  });
});
