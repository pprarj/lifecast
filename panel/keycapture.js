// keycapture.js
// Lifecast - while Settings waits for the actor panel's new key, the keyboard
// is for it and for nothing else.
//
// Loaded before every other script that listens to the keyboard: the listeners
// here are on window, in the capture phase and the first registered, so a key
// pressed while it listens reaches no other listener of the page - the exit
// key, the undo, the Likeness's key, a focused button - and no default action.
//
// Where the page can name the key (Magelight) it is told to whoever asked. On
// Prisma the page's key has no code, and the DLL hears the key on the game's
// input instead; the page only keeps quiet. Escape has a name on both.
"use strict";

const LifecastKeyCapture = (() => {
  const AFTER_MS = 300; // the press another ear answered may reach the page late
  const MODIFIERS = ["ShiftLeft", "ShiftRight", "ControlLeft", "ControlRight", "AltLeft", "AltRight"];
  let on = false;
  let heard = null;
  let until = 0;
  const swallowed = new Set(); // what went down here comes up here

  function mute(e) {
    e.preventDefault();
    e.stopImmediatePropagation();
  }

  window.addEventListener("keydown", (e) => {
    const id = e.code || e.keyCode;
    if (!on && performance.now() >= until && !(e.repeat && swallowed.has(id))) {
      return;
    }
    swallowed.add(id);
    mute(e);
    if (!on || e.repeat) {
      return;
    }
    const code = e.code || (e.key === "Escape" || e.keyCode === 27 ? "Escape" : "");
    if (code && !MODIFIERS.includes(code) && heard) {
      heard(code);
    }
  }, true);

  window.addEventListener("keyup", (e) => {
    if (swallowed.delete(e.code || e.keyCode)) {
      mute(e);
    }
  }, true);

  // The text a key makes.
  window.addEventListener("keypress", (e) => {
    if (on || performance.now() < until) {
      mute(e);
    }
  }, true);

  window.addEventListener("blur", () => swallowed.clear());

  return {
    start(fn) {
      heard = fn;
      on = true;
    },
    stop() {
      if (on) {
        on = false;
        until = performance.now() + AFTER_MS;
      }
      heard = null;
    },
    active() {
      return on;
    },
  };
})();
