// actorkey.js
// Lifecast - the key that opens the actor panel, in Settings.
//
// The DLL owns the key and its modifiers (Panel/ActorKey.h): it decides what is
// accepted, says why when it is not, and answers every act with the pair in
// force. This section shows that answer and sends what the player does. Change
// listens for the next key; the boxes are the modifiers; Reset is F10 alone.
//
//   dll -> page  "actor-key"  { key, modifiers, text, listening, why, warn }
//   page -> dll  "actor-key-get", "actor-key-listen" { on },
//                "actor-key-heard" { code }, "actor-key-set" { modifiers },
//                "actor-key-reset"
"use strict";

(() => {
  const SHIFT = 1;
  const CTRL = 2;
  const ALT = 4;

  let state = { text: "F10", modifiers: 0, listening: false, why: "", warn: "" };

  const el = LifecastControls.el;
  const section = LifecastControls.section("Actor panel key", { open: true });

  const about = el("span", "delegate-note", "Opens and closes the skin and body panel in the game world.");
  const text = el("div", "actor-key-text", "");
  text.setAttribute("aria-live", "polite");

  const row = el("div", "actor-key-row");
  const change = el("button", "panel-button", "Change");
  change.type = "button";
  const reset = el("button", "panel-button", "Reset to F10");
  reset.type = "button";
  row.append(change, reset);

  const boxes = el("div", "actor-key-row");
  const inputs = [];
  for (const [label, bit] of [["Shift", SHIFT], ["Ctrl", CTRL], ["Alt", ALT]]) {
    const wrap = el("label", "actor-key-box");
    const input = document.createElement("input");
    input.type = "checkbox";
    input.setAttribute("aria-label", label + " is held with the actor panel key");
    input.addEventListener("change", () => {
      let modifiers = 0;
      for (const [i, b] of inputs) {
        modifiers |= i.checked ? b : 0;
      }
      LifecastBridge.send("actor-key-set", { modifiers: modifiers });
    });
    inputs.push([input, bit]);
    wrap.append(input, el("span", "", label));
    boxes.appendChild(wrap);
  }

  const why = el("div", "actor-key-why", "");
  why.setAttribute("role", "alert");
  const warn = el("div", "actor-key-warn", "");

  section.body.append(about, text, row, boxes, why, warn);
  LifecastControls.mount(section, "actor-key");

  function render() {
    text.textContent = state.listening ? "Press a key (Esc cancels)" : state.text;
    change.textContent = state.listening ? "Cancel" : "Change";
    change.classList.toggle("is-on", state.listening);
    change.setAttribute("aria-pressed", state.listening ? "true" : "false");
    reset.disabled = state.listening;
    for (const [input, bit] of inputs) {
      input.checked = (state.modifiers & bit) !== 0;
      input.disabled = state.listening;
    }
    why.textContent = state.why;
    why.hidden = state.why === "";
    warn.textContent = state.warn;
    warn.hidden = state.warn === "";
    document.dispatchEvent(new CustomEvent("lifecast-pad-refresh"));
  }

  function heard(code) {
    LifecastBridge.send("actor-key-heard", { code: code });
  }

  change.addEventListener("click", () => {
    if (state.listening || LifecastKeyCapture.active()) {
      LifecastKeyCapture.stop();
      LifecastBridge.send("actor-key-listen", { on: false });
      return;
    }
    // Quiet from the click on, not from the DLL's answer.
    LifecastKeyCapture.start(heard);
    if (!LifecastBridge.send("actor-key-listen", { on: true })) {
      LifecastKeyCapture.stop();
    }
  });

  reset.addEventListener("click", () => {
    LifecastBridge.send("actor-key-reset", {});
  });

  LifecastBridge.on("actor-key", (data) => {
    const was = state.listening;
    state = {
      text: String((data && data.text) || "?"),
      modifiers: (data && data.modifiers) | 0,
      listening: !!(data && data.listening === true),
      why: String((data && data.why) || ""),
      warn: String((data && data.warn) || ""),
    };
    if (state.listening) {
      LifecastKeyCapture.start(heard);
    } else {
      LifecastKeyCapture.stop();
    }
    render();
    if (was && !state.listening) {
      change.focus();
    }
  });

  LifecastBridge.whenAttached((ok) => {
    if (ok) {
      LifecastBridge.send("actor-key-get", {});
    }
  });

  render();
})();
