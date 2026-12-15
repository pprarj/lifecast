// cursor.js
// Lifecast - Settings: the speed of the cursor on this page (D454, D455).
//
// By default the cursor on the page moves as the cursor of RaceMenu and of the
// game's menus. This section is the player's way to make it slower or faster:
// 0.25x to 3.00x, in steps of 0.05. The DLL keeps the value ("cursorSpeed",
// settings.js) and applies it at once (Panel/Cursor.h); the page only shows
// it and sends what the player picks. A value is sent on release, never while
// the handle is dragged: the cursor that drags it would change speed under
// the hand.
//
// The section is drawn only when the DLL's settings carry the key: the
// Skyrim VR DLL has none (the pointer there is the laser).
"use strict";

(() => {
  const MIN = 0.25;
  const MAX = 3.0;
  const STEP = 0.05;
  const DEFAULT = 1.0;

  const el = LifecastControls.el;
  let section = null;
  let input = null;
  let value = null;
  let down = null;
  let up = null;
  let reset = null;

  function text(v) {
    return v.toFixed(2) + "x";
  }

  // On the step and in the range, as the DLL accepts it.
  function snap(v) {
    const s = Math.round(v / STEP) * STEP;
    return Math.round(Math.min(MAX, Math.max(MIN, s)) * 100) / 100;
  }

  function show(v) {
    value.textContent = text(v);
    input.value = String(v);
    down.disabled = v <= MIN + 0.001;
    up.disabled = v >= MAX - 0.001;
    reset.disabled = Math.abs(v - DEFAULT) < 0.001;
  }

  function put(v) {
    const s = snap(v);
    show(s);
    LifecastSettings.set("cursorSpeed", s);
  }

  function build() {
    section = LifecastControls.section("Cursor speed", { open: true });
    const about = el("span", "delegate-note",
      "How fast the cursor moves on this page. At 1.00x it moves as in RaceMenu and the game's menus.");

    const wrap = el("div", "slider");
    const name = el("span", "slider-name", "Speed");
    value = el("span", "slider-value", "--");
    input = el("input");
    input.type = "range";
    input.min = String(MIN);
    input.max = String(MAX);
    input.step = String(STEP);
    input.value = String(DEFAULT);
    input.setAttribute("aria-label", "Cursor speed");
    down = el("button", "step-button", "<");
    up = el("button", "step-button", ">");
    down.type = "button";
    up.type = "button";
    const track = el("div", "slider-track");
    track.append(down, input, up);
    wrap.append(name, value, track);

    const row = el("div", "actor-key-row");
    reset = el("button", "panel-button", "Reset to " + text(DEFAULT));
    reset.type = "button";
    row.appendChild(reset);

    input.addEventListener("input", () => {
      value.textContent = text(snap(Number(input.value)));
    });
    input.addEventListener("change", () => put(Number(input.value)));
    down.addEventListener("click", () => put(Number(input.value) - STEP));
    up.addEventListener("click", () => put(Number(input.value) + STEP));
    reset.addEventListener("click", () => put(DEFAULT));

    section.body.append(about, wrap, row);
    LifecastControls.mount(section, "cursor-speed");
  }

  LifecastSettings.onChange(() => {
    const v = LifecastSettings.get("cursorSpeed");
    if (typeof v !== "number") {
      return;
    }
    if (!section) {
      build();
    }
    show(v);
  });
})();
