export const OP = Object.freeze({
  KEY_DOWN: 1,
  KEY_UP: 2,
  MOUSE_MOVE: 3,
  MOUSE_BUTTONS: 4,
  RELEASE_ALL: 5,
  PING: 6,
});

export const MOD = Object.freeze({
  LCTRL: 0x01,
  LSHIFT: 0x02,
  LALT: 0x04,
  LGUI: 0x08,
  RCTRL: 0x10,
  RSHIFT: 0x20,
  RALT: 0x40,
  RGUI: 0x80,
});

export const MOUSE_BTN = Object.freeze({
  LEFT: 0x01,
  RIGHT: 0x02,
  MIDDLE: 0x04,
});

export const CODE_TO_HID = Object.freeze((() => {
  const m = {
    Digit0: 0x27, Enter: 0x28, Escape: 0x29, Backspace: 0x2a, Tab: 0x2b,
    Space: 0x2c, Minus: 0x2d, Equal: 0x2e, BracketLeft: 0x2f, BracketRight: 0x30,
    Backslash: 0x31, Semicolon: 0x33, Quote: 0x34, Backquote: 0x35, Comma: 0x36,
    Period: 0x37, Slash: 0x38, CapsLock: 0x39, PrintScreen: 0x46, ScrollLock: 0x47,
    Pause: 0x48, Insert: 0x49, Home: 0x4a, PageUp: 0x4b, Delete: 0x4c, End: 0x4d,
    PageDown: 0x4e, ArrowRight: 0x4f, ArrowLeft: 0x50, ArrowDown: 0x51, ArrowUp: 0x52,
    NumLock: 0x53, NumpadDivide: 0x54, NumpadMultiply: 0x55, NumpadSubtract: 0x56,
    NumpadAdd: 0x57, NumpadEnter: 0x58, Numpad0: 0x62, NumpadDecimal: 0x63,
    IntlBackslash: 0x64, ContextMenu: 0x65, NumpadEqual: 0x67,
  };
  for (let i = 0; i < 26; i++) m[`Key${String.fromCharCode(65 + i)}`] = 0x04 + i;
  for (let i = 1; i <= 9; i++) { m[`Digit${i}`] = 0x1d + i; m[`Numpad${i}`] = 0x58 + i; }
  for (let i = 1; i <= 12; i++) m[`F${i}`] = 0x39 + i;
  return m;
})());

function clampI8(v) {
  const n = Math.round(Number(v) || 0);
  return n > 127 ? 127 : n < -127 ? -127 : n;
}

export function encodeKeyDown(keycode, modifiers = 0) {
  return new Uint8Array([OP.KEY_DOWN, keycode & 0xff, modifiers & 0xff]);
}

export function encodeKeyUp(keycode, modifiers = 0) {
  return new Uint8Array([OP.KEY_UP, keycode & 0xff, modifiers & 0xff]);
}

export function encodeMouseMove(dx, dy, wheel = 0) {
  return new Uint8Array([OP.MOUSE_MOVE, clampI8(dx) & 0xff, clampI8(dy) & 0xff, clampI8(wheel) & 0xff]);
}

export function encodeMouseButtons(buttons) {
  return new Uint8Array([OP.MOUSE_BUTTONS, buttons & 0xff]);
}

export function encodeReleaseAll() {
  return new Uint8Array([OP.RELEASE_ALL]);
}

export function encodePing() {
  return new Uint8Array([OP.PING]);
}

export function createKeyboardTracker(options = {}) {
  const isMac = Boolean(options.isMac);
  let macCmdToCtrl = Boolean(options.macCmdToCtrl);
  const heldMods = new Map();
  const pressedKeys = new Set();
  const metaChordKeys = new Set();
  const remappedEscapeKeys = new Set();

  function modBitFor(code) {
    if (code === 'ControlLeft') return MOD.LCTRL;
    if (code === 'ShiftLeft') return MOD.LSHIFT;
    if (code === 'AltLeft') return MOD.LALT;
    if (code === 'MetaLeft' || code === 'OSLeft') return macCmdToCtrl ? MOD.LCTRL : MOD.LGUI;
    if (code === 'ControlRight') return MOD.RCTRL;
    if (code === 'ShiftRight') return MOD.RSHIFT;
    if (code === 'AltRight') return MOD.RALT;
    if (code === 'MetaRight' || code === 'OSRight') return macCmdToCtrl ? MOD.RCTRL : MOD.RGUI;
    return 0;
  }

  function isMeta(c) {
    return c === 'MetaLeft' || c === 'MetaRight' || c === 'OSLeft' || c === 'OSRight';
  }

  function hasMetaHeld() {
    return heldMods.has('MetaLeft') || heldMods.has('MetaRight') || heldMods.has('OSLeft') || heldMods.has('OSRight');
  }

  function modMask(e) {
    let mask = 0;
    for (const bit of heldMods.values()) mask |= bit;
    if (e) {
      if (e.ctrlKey && !(mask & (MOD.LCTRL | MOD.RCTRL))) mask |= MOD.LCTRL;
      if (e.shiftKey && !(mask & (MOD.LSHIFT | MOD.RSHIFT))) mask |= MOD.LSHIFT;
      if (e.altKey && !(mask & (MOD.LALT | MOD.RALT))) mask |= MOD.LALT;
      if (e.metaKey && !hasMetaHeld()) mask |= macCmdToCtrl ? MOD.LCTRL : MOD.LGUI;
    }
    return mask;
  }

  function handleKeyDown(e, ctx = {}) {
    if (!e || e.repeat || e.isComposing || e.keyCode === 229 || !e.code) return [];
    const code = e.code;
    const bit = modBitFor(code);
    if (bit) {
      heldMods.set(code, bit);
      if (isMac && isMeta(code)) {
        for (const hid of pressedKeys) metaChordKeys.add(hid);
      }
      return [encodeKeyDown(0, modMask(e))];
    }
    const mask = modMask(e);
    if (isMac && code === 'CapsLock') return [encodeKeyDown(0x39, mask), encodeKeyUp(0x39, mask)];

    const hasCtrl = Boolean(e.ctrlKey || heldMods.has('ControlLeft') || heldMods.has('ControlRight'));
    const hasAlt = Boolean(e.altKey || heldMods.has('AltLeft') || heldMods.has('AltRight'));
    if (!e.metaKey && !e.shiftKey && ((code === 'BracketLeft' && hasCtrl && !hasAlt) || (code === 'Backspace' && hasAlt && !hasCtrl))) {
      remappedEscapeKeys.add(code);
      pressedKeys.add(0x29);
      return [encodeKeyDown(0x29, 0)];
    }
    if (code === 'Escape' && ctx.pointerLocked) return [];

    const hid = CODE_TO_HID[code];
    if (!hid) return [];

    const frames = [];
    if (isMac && (e.metaKey || hasMetaHeld())) {
      for (const prev of metaChordKeys) {
        frames.push(encodeKeyUp(prev, mask));
        pressedKeys.delete(prev);
      }
      metaChordKeys.clear();
      metaChordKeys.add(hid);
    }
    pressedKeys.add(hid);
    frames.push(encodeKeyDown(hid, mask));
    return frames;
  }

  function handleKeyUp(e, ctx = {}) {
    if (!e || e.isComposing || e.keyCode === 229 || !e.code) return [];
    const code = e.code;
    if (modBitFor(code)) {
      const prevMask = modMask();
      heldMods.delete(code);
      const nextMask = modMask(e);
      const frames = [];
      if (isMac && isMeta(code) && !hasMetaHeld() && metaChordKeys.size) {
        for (const hid of metaChordKeys) {
          frames.push(encodeKeyUp(hid, prevMask));
          pressedKeys.delete(hid);
        }
        metaChordKeys.clear();
      }
      frames.push(encodeKeyUp(0, nextMask));
      return frames;
    }
    if (remappedEscapeKeys.delete(code)) {
      pressedKeys.delete(0x29);
      return [encodeKeyUp(0x29, 0)];
    }
    const mask = modMask(e);
    if (isMac && code === 'CapsLock') return [encodeKeyDown(0x39, mask), encodeKeyUp(0x39, mask)];
    if (code === 'Escape' && !pressedKeys.has(0x29)) return [];

    const hid = CODE_TO_HID[code];
    if (!hid) return [];
    metaChordKeys.delete(hid);
    pressedKeys.delete(hid);
    return [encodeKeyUp(hid, mask)];
  }

  return {
    handleKeyDown,
    handleKeyUp,
    setMacCmdToCtrl(enabled) { macCmdToCtrl = Boolean(enabled); },
    reset() {
      heldMods.clear();
      pressedKeys.clear();
      metaChordKeys.clear();
      remappedEscapeKeys.clear();
    },
  };
}

export function createWheelNormalizer() {
  let accum = 0;
  return {
    normalize(yOrEv, mode = 0) {
      const raw = typeof yOrEv === 'object' && yOrEv ? (mode = yOrEv.deltaMode || 0, yOrEv.deltaY) : yOrEv;
      const scale = mode === 1 ? 33 : mode === 2 ? 400 : 1;
      accum += (-(Number(raw) || 0) * scale) / 40;
      const step = Math.trunc(accum);
      accum -= step;
      const clamped = step > 10 ? 10 : step < -10 ? -10 : step;
      return clamped === 0 ? 0 : clamped;
    },
    reset() { accum = 0; },
  };
}

export function createMouseAccumulator(options = {}) {
  const clampS = (s) => { const n = Number(s); return Number.isFinite(n) ? (n > 3 ? 3 : n < 0.2 ? 0.2 : n) : 1; };
  let sens = clampS(options.sensitivity ?? 1);
  let rx = 0;
  let ry = 0;
  return {
    setSensitivity(s) { sens = clampS(s); },
    getSensitivity() { return sens; },
    add(dx, dy) { rx += (Number(dx) || 0) * sens; ry += (Number(dy) || 0) * sens; },
    hasPending() { return Math.trunc(rx) !== 0 || Math.trunc(ry) !== 0; },
    flush() {
      const dx = clampI8(Math.trunc(rx));
      const dy = clampI8(Math.trunc(ry));
      rx -= dx;
      ry -= dy;
      return { dx: dx === 0 ? 0 : dx, dy: dy === 0 ? 0 : dy };
    },
    reset() { rx = 0; ry = 0; },
  };
}
