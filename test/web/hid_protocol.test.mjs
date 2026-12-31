import test from 'node:test';
import assert from 'node:assert/strict';

import {
  OP,
  MOD,
  MOUSE_BTN,
  CODE_TO_HID,
  encodeKeyDown,
  encodeKeyUp,
  encodeMouseMove,
  encodeMouseButtons,
  encodeReleaseAll,
  encodePing,
  createKeyboardTracker,
  createWheelNormalizer,
  createMouseAccumulator,
} from '../../web/hid_protocol.js';

test('OP constants and MOD bitmasks match binary protocol', () => {
  assert.deepEqual(OP, {
    KEY_DOWN: 1,
    KEY_UP: 2,
    MOUSE_MOVE: 3,
    MOUSE_BUTTONS: 4,
    RELEASE_ALL: 5,
    PING: 6,
  });

  assert.deepEqual(MOD, {
    LCTRL: 0x01,
    LSHIFT: 0x02,
    LALT: 0x04,
    LGUI: 0x08,
    RCTRL: 0x10,
    RSHIFT: 0x20,
    RALT: 0x40,
    RGUI: 0x80,
  });

  assert.deepEqual(MOUSE_BTN, {
    LEFT: 0x01,
    RIGHT: 0x02,
    MIDDLE: 0x04,
  });
});

test('CODE_TO_HID maps US-QWERTY keys accurately', () => {
  // KeyA..KeyZ -> 0x04..0x1D
  for (let i = 0; i < 26; i++) {
    const letter = String.fromCharCode(65 + i);
    assert.equal(CODE_TO_HID[`Key${letter}`], 0x04 + i);
  }

  // Digit1..Digit9 -> 0x1E..0x26, Digit0 -> 0x27
  for (let d = 1; d <= 9; d++) {
    assert.equal(CODE_TO_HID[`Digit${d}`], 0x1d + d);
  }
  assert.equal(CODE_TO_HID.Digit0, 0x27);

  // Core editing & navigation
  assert.equal(CODE_TO_HID.Enter, 0x28);
  assert.equal(CODE_TO_HID.Escape, 0x29);
  assert.equal(CODE_TO_HID.Backspace, 0x2a);
  assert.equal(CODE_TO_HID.Tab, 0x2b);
  assert.equal(CODE_TO_HID.Space, 0x2c);

  // Punctuation
  assert.equal(CODE_TO_HID.Minus, 0x2d);
  assert.equal(CODE_TO_HID.Equal, 0x2e);
  assert.equal(CODE_TO_HID.BracketLeft, 0x2f);
  assert.equal(CODE_TO_HID.BracketRight, 0x30);
  assert.equal(CODE_TO_HID.Backslash, 0x31);
  assert.equal(CODE_TO_HID.Semicolon, 0x33);
  assert.equal(CODE_TO_HID.Quote, 0x34);
  assert.equal(CODE_TO_HID.Backquote, 0x35);
  assert.equal(CODE_TO_HID.Comma, 0x36);
  assert.equal(CODE_TO_HID.Period, 0x37);
  assert.equal(CODE_TO_HID.Slash, 0x38);
  assert.equal(CODE_TO_HID.CapsLock, 0x39);

  // F1..F12 -> 0x3A..0x45
  for (let f = 1; f <= 12; f++) {
    assert.equal(CODE_TO_HID[`F${f}`], 0x39 + f);
  }

  // Nav cluster & arrows
  assert.equal(CODE_TO_HID.Insert, 0x49);
  assert.equal(CODE_TO_HID.Home, 0x4a);
  assert.equal(CODE_TO_HID.PageUp, 0x4b);
  assert.equal(CODE_TO_HID.Delete, 0x4c);
  assert.equal(CODE_TO_HID.End, 0x4d);
  assert.equal(CODE_TO_HID.PageDown, 0x4e);
  assert.equal(CODE_TO_HID.ArrowRight, 0x4f);
  assert.equal(CODE_TO_HID.ArrowLeft, 0x50);
  assert.equal(CODE_TO_HID.ArrowDown, 0x51);
  assert.equal(CODE_TO_HID.ArrowUp, 0x52);

  // Numpad
  assert.equal(CODE_TO_HID.NumLock, 0x53);
  assert.equal(CODE_TO_HID.NumpadDivide, 0x54);
  assert.equal(CODE_TO_HID.NumpadMultiply, 0x55);
  assert.equal(CODE_TO_HID.NumpadSubtract, 0x56);
  assert.equal(CODE_TO_HID.NumpadAdd, 0x57);
  assert.equal(CODE_TO_HID.NumpadEnter, 0x58);
  for (let n = 1; n <= 9; n++) {
    assert.equal(CODE_TO_HID[`Numpad${n}`], 0x58 + n);
  }
  assert.equal(CODE_TO_HID.Numpad0, 0x62);
  assert.equal(CODE_TO_HID.NumpadDecimal, 0x63);
});

test('binary frame encoders produce exact Uint8Array bytes and clamp int8 to [-127, 127]', () => {
  assert.deepEqual(
    encodeKeyDown(0x04, MOD.LCTRL | MOD.LSHIFT),
    new Uint8Array([OP.KEY_DOWN, 0x04, 0x03]),
  );
  assert.deepEqual(
    encodeKeyUp(0x04, MOD.LCTRL),
    new Uint8Array([OP.KEY_UP, 0x04, 0x01]),
  );
  assert.deepEqual(
    encodeMouseMove(10, -20, 3),
    new Uint8Array([OP.MOUSE_MOVE, 10, 0xec, 3]),
  );
  // Clamping: +200 -> 127 (0x7F), -128 -> -127 (0x81), -200 -> -127 (0x81)
  assert.deepEqual(
    encodeMouseMove(200, -128, -200),
    new Uint8Array([OP.MOUSE_MOVE, 127, 0x81, 0x81]),
  );
  assert.deepEqual(
    encodeMouseButtons(MOUSE_BTN.LEFT | MOUSE_BTN.MIDDLE),
    new Uint8Array([OP.MOUSE_BUTTONS, 0x05]),
  );
  assert.deepEqual(encodeReleaseAll(), new Uint8Array([OP.RELEASE_ALL]));
  assert.deepEqual(encodePing(), new Uint8Array([OP.PING]));
});

test('keyboard tracker handles normal keydown/keyup, modifiers, repeat, and IME composition', () => {
  const kb = createKeyboardTracker({ isMac: false, macCmdToCtrl: false });

  // Ignores repeat, isComposing, keyCode 229, and unmapped keys
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA', repeat: true }), []);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA', isComposing: true }), []);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA', keyCode: 229 }), []);
  assert.deepEqual(kb.handleKeyDown({ code: 'UnknownKey' }), []);

  // Modifier + key chord
  assert.deepEqual(kb.handleKeyDown({ code: 'ControlLeft', ctrlKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'ShiftRight', ctrlKey: true, shiftKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL | MOD.RSHIFT]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA', ctrlKey: true, shiftKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x04, MOD.LCTRL | MOD.RSHIFT]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'KeyA', ctrlKey: true, shiftKey: true }), [
    new Uint8Array([OP.KEY_UP, 0x04, MOD.LCTRL | MOD.RSHIFT]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'ShiftRight', ctrlKey: true }), [
    new Uint8Array([OP.KEY_UP, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'ControlLeft' }), [
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);
});

test('Mac Cmd -> Android Ctrl remaps MetaLeft/MetaRight when enabled and uses LGUI/RGUI when disabled', () => {
  const mapped = createKeyboardTracker({ isMac: true, macCmdToCtrl: true });
  assert.deepEqual(mapped.handleKeyDown({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(mapped.handleKeyDown({ code: 'MetaRight', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL | MOD.RCTRL]),
  ]);
  assert.deepEqual(mapped.handleKeyUp({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_UP, 0x00, MOD.RCTRL]),
  ]);
  assert.deepEqual(mapped.handleKeyUp({ code: 'MetaRight', metaKey: false }), [
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);

  const unmapped = createKeyboardTracker({ isMac: true, macCmdToCtrl: false });
  assert.deepEqual(unmapped.handleKeyDown({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LGUI]),
  ]);
  assert.deepEqual(unmapped.handleKeyUp({ code: 'MetaLeft', metaKey: false }), [
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);
});

test('macOS Cmd keyup-swallowing fix synthesizes KEY_UP on Meta release and between chords', () => {
  const kb = createKeyboardTracker({ isMac: true, macCmdToCtrl: true });

  // Case 1: Cmd+C where macOS swallows KeyC keyup
  assert.deepEqual(kb.handleKeyDown({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyC', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x06, MOD.LCTRL]),
  ]);
  // Releasing MetaLeft without prior KeyC keyup must synthesize KEY_UP for KeyC (0x06) before releasing MetaLeft
  assert.deepEqual(kb.handleKeyUp({ code: 'MetaLeft', metaKey: false }), [
    new Uint8Array([OP.KEY_UP, 0x06, MOD.LCTRL]),
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);

  // Case 2: Cmd+A then Cmd+C while holding MetaLeft (no KeyA keyup received)
  assert.deepEqual(kb.handleKeyDown({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x04, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyC', metaKey: true }), [
    new Uint8Array([OP.KEY_UP, 0x04, MOD.LCTRL]),
    new Uint8Array([OP.KEY_DOWN, 0x06, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'MetaLeft', metaKey: false }), [
    new Uint8Array([OP.KEY_UP, 0x06, MOD.LCTRL]),
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);

  // Case 3: Pre-Meta rollover (KeyA down -> MetaLeft down -> KeyA up swallowed -> MetaLeft up)
  assert.deepEqual(kb.handleKeyDown({ code: 'KeyA' }), [
    new Uint8Array([OP.KEY_DOWN, 0x04, 0x00]),
  ]);
  assert.deepEqual(kb.handleKeyDown({ code: 'MetaLeft', metaKey: true }), [
    new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'MetaLeft', metaKey: false }), [
    new Uint8Array([OP.KEY_UP, 0x04, MOD.LCTRL]),
    new Uint8Array([OP.KEY_UP, 0x00, 0x00]),
  ]);
});

test('macOS CapsLock emits KEY_DOWN + KEY_UP tap on both keydown and keyup toggle', () => {
  const macKb = createKeyboardTracker({ isMac: true, macCmdToCtrl: true });
  assert.deepEqual(macKb.handleKeyDown({ code: 'CapsLock' }), [
    new Uint8Array([OP.KEY_DOWN, 0x39, 0x00]),
    new Uint8Array([OP.KEY_UP, 0x39, 0x00]),
  ]);
  assert.deepEqual(macKb.handleKeyUp({ code: 'CapsLock' }), [
    new Uint8Array([OP.KEY_DOWN, 0x39, 0x00]),
    new Uint8Array([OP.KEY_UP, 0x39, 0x00]),
  ]);

  const winKb = createKeyboardTracker({ isMac: false, macCmdToCtrl: false });
  assert.deepEqual(winKb.handleKeyDown({ code: 'CapsLock' }), [
    new Uint8Array([OP.KEY_DOWN, 0x39, 0x00]),
  ]);
  assert.deepEqual(winKb.handleKeyUp({ code: 'CapsLock' }), [
    new Uint8Array([OP.KEY_UP, 0x39, 0x00]),
  ]);
});

test('Browser-safe Android Back/Escape chords and plain Escape pointerLock behavior', () => {
  const kb = createKeyboardTracker({ isMac: false, macCmdToCtrl: false });

  // Plain Escape: ignored when pointerLocked=true, and stray keyup after Pointer Lock exits is suppressed
  assert.deepEqual(kb.handleKeyDown({ code: 'Escape' }, { pointerLocked: true }), []);
  assert.deepEqual(kb.handleKeyUp({ code: 'Escape' }, { pointerLocked: true }), []);
  assert.deepEqual(kb.handleKeyUp({ code: 'Escape' }, { pointerLocked: false }), []);

  assert.deepEqual(kb.handleKeyDown({ code: 'Escape' }, { pointerLocked: false }), [
    new Uint8Array([OP.KEY_DOWN, 0x29, 0x00]),
  ]);
  assert.deepEqual(kb.handleKeyUp({ code: 'Escape' }, { pointerLocked: false }), [
    new Uint8Array([OP.KEY_UP, 0x29, 0x00]),
  ]);

  // Ctrl+BracketLeft (Ctrl+[) while pointerLocked=true emits Escape (0x29) with modifiers stripped
  assert.deepEqual(
    kb.handleKeyDown({ code: 'ControlLeft', ctrlKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LCTRL])],
  );
  assert.deepEqual(
    kb.handleKeyDown({ code: 'BracketLeft', ctrlKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_DOWN, 0x29, 0x00])],
  );
  assert.deepEqual(
    kb.handleKeyUp({ code: 'BracketLeft', ctrlKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_UP, 0x29, 0x00])],
  );
  assert.deepEqual(
    kb.handleKeyUp({ code: 'ControlLeft', ctrlKey: false }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_UP, 0x00, 0x00])],
  );

  // Alt+Backspace while pointerLocked=true emits Escape (0x29) with modifiers stripped
  assert.deepEqual(
    kb.handleKeyDown({ code: 'AltLeft', altKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_DOWN, 0x00, MOD.LALT])],
  );
  assert.deepEqual(
    kb.handleKeyDown({ code: 'Backspace', altKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_DOWN, 0x29, 0x00])],
  );
  assert.deepEqual(
    kb.handleKeyUp({ code: 'Backspace', altKey: true }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_UP, 0x29, 0x00])],
  );
  assert.deepEqual(
    kb.handleKeyUp({ code: 'AltLeft', altKey: false }, { pointerLocked: true }),
    [new Uint8Array([OP.KEY_UP, 0x00, 0x00])],
  );
});

test('wheel normalizer handles deltaMode scaling, sign inversion, fractional remainder, and clamping', () => {
  const wheel = createWheelNormalizer();

  // deltaMode 0 (PIXEL): 40px per detent, deltaY > 0 -> negative HID wheel (scroll down)
  assert.equal(wheel.normalize(20, 0), 0);
  assert.equal(wheel.normalize(20, 0), -1);
  assert.equal(wheel.normalize(-80, 0), 2);

  // deltaMode 1 (LINE): 33x -> 1 line = -33/40 = -0.825 -> 0, 2nd line = -1.65 -> -1 (rem -0.65)
  wheel.reset();
  assert.equal(wheel.normalize(1, 1), 0);
  assert.equal(wheel.normalize(1, 1), -1);

  // deltaMode 2 (PAGE): 400x -> -1 page = +10 detents; large burst clamped to [-10, 10]
  wheel.reset();
  assert.equal(wheel.normalize(-1, 2), 10);
  assert.equal(wheel.normalize(5, 2), -10);
  assert.equal(wheel.normalize(-5, 2), 10);
});

test('mouse accumulator scales fractional sensitivity and splits large flicks into [-127, 127] chunks', () => {
  const acc = createMouseAccumulator({ sensitivity: 0.5 });
  assert.equal(acc.getSensitivity(), 0.5);

  acc.add(1, 1);
  assert.deepEqual(acc.flush(), { dx: 0, dy: 0 });
  acc.add(1, 1);
  assert.deepEqual(acc.flush(), { dx: 1, dy: 1 });

  // Sensitivity clamping
  acc.setSensitivity(10);
  assert.equal(acc.getSensitivity(), 3.0);
  acc.setSensitivity(0.01);
  assert.equal(acc.getSensitivity(), 0.2);

  // Large flick remainder preservation
  acc.reset();
  acc.setSensitivity(1.0);
  acc.add(300, -260);
  assert.equal(acc.hasPending(), true);
  assert.deepEqual(acc.flush(), { dx: 127, dy: -127 });
  assert.deepEqual(acc.flush(), { dx: 127, dy: -127 });
  assert.deepEqual(acc.flush(), { dx: 46, dy: -6 });
  assert.equal(acc.hasPending(), false);
  assert.deepEqual(acc.flush(), { dx: 0, dy: 0 });
});
