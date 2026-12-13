// actorkey.js
// Lifecast - the keys the DLL listens for in the game world, in Settings: the
// one that opens the actor panel, and the one that opens the character editor
// on an NPC (D391).
//
// The DLL owns each key and its modifiers (Panel/ActorKey.h): it decides what
// is accepted, says why when it is not, and answers every act with the pair in
// force. Each section shows that answer and sends what the player does. Change
// listens for the next key; the boxes are the modifiers; Reset goes back to the
// default the DLL names. One key is listened for at a time, so starting one
// stops the other.
//
//   dll -> page  "<p>"  { key, modifiers, text, reset, listening, why, warn }
//   page -> dll  "<p>-get", "<p>-listen" { on }, "<p>-heard" { code },
//                "<p>-set" { modifiers }, "<p>-reset"
//   with <p> = "actor-key" or "npc-key"
//
// The Skyrim VR DLL has no editor over an NPC (D434): its section leaves the
// page when the DLL says it is the VR one.
"use strict";

(() => {
  const SHIFT = 1;
  const CTRL = 2;
  const ALT = 4;

  const el = LifecastControls.el;
  let owner = null; // the section the shared key capture listens for

  function keySection(a_prefix, a_title, a_about, a_held, a_default) {
    let state = { text: a_default, reset: a_default, modifiers: 0, listening: false, why: "", warn: "" };
    const me = {};

    const section = LifecastControls.section(a_title, { open: true });
    const about = el("span", "delegate-note", a_about);
    const text = el("div", "actor-key-text", "");
    text.setAttribute("aria-live", "polite");

    const row = el("div", "actor-key-row");
    const change = el("button", "panel-button", "Change");
    change.type = "button";
    const reset = el("button", "panel-button", "Reset to " + a_default);
    reset.type = "button";
    row.append(change, reset);

    const boxes = el("div", "actor-key-row");
    const inputs = [];
    for (const [label, bit] of [["Shift", SHIFT], ["Ctrl", CTRL], ["Alt", ALT]]) {
      const wrap = el("label", "actor-key-box");
      const input = document.createElement("input");
      input.type = "checkbox";
      input.setAttribute("aria-label", label + " is held with " + a_held);
      input.addEventListener("change", () => {
        let modifiers = 0;
        for (const [i, b] of inputs) {
          modifiers |= i.checked ? b : 0;
        }
        LifecastBridge.send(a_prefix + "-set", { modifiers: modifiers });
      });
      inputs.push([input, bit]);
      wrap.append(input, el("span", "", label));
      boxes.appendChild(wrap);
    }

    const why = el("div", "actor-key-why", "");
    why.setAttribute("role", "alert");
    const warn = el("div", "actor-key-warn", "");

    section.body.append(about, text, row, boxes, why, warn);
    LifecastControls.mount(section, a_prefix);

    function render() {
      text.textContent = state.listening ? "Press a key (Esc cancels)" : state.text;
      change.textContent = state.listening ? "Cancel" : "Change";
      change.classList.toggle("is-on", state.listening);
      change.setAttribute("aria-pressed", state.listening ? "true" : "false");
      reset.textContent = "Reset to " + state.reset;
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
      LifecastBridge.send(a_prefix + "-heard", { code: code });
    }

    function listen() {
      owner = me;
      LifecastKeyCapture.start(heard);
    }

    function quiet() {
      if (owner === me) {
        owner = null;
        LifecastKeyCapture.stop();
      }
    }

    change.addEventListener("click", () => {
      if (state.listening || owner === me) {
        quiet();
        LifecastBridge.send(a_prefix + "-listen", { on: false });
        return;
      }
      // Quiet from the click on, not from the DLL's answer.
      listen();
      if (!LifecastBridge.send(a_prefix + "-listen", { on: true })) {
        quiet();
      }
    });

    reset.addEventListener("click", () => {
      LifecastBridge.send(a_prefix + "-reset", {});
    });

    LifecastBridge.on(a_prefix, (data) => {
      const was = state.listening;
      state = {
        text: String((data && data.text) || "?"),
        reset: String((data && data.reset) || a_default),
        modifiers: (data && data.modifiers) | 0,
        listening: !!(data && data.listening === true),
        why: String((data && data.why) || ""),
        warn: String((data && data.warn) || ""),
      };
      if (state.listening) {
        listen();
      } else {
        // The other section may hold the capture by now; leave it to it.
        quiet();
      }
      render();
      if (was && !state.listening) {
        change.focus();
      }
    });

    LifecastBridge.whenAttached((ok) => {
      if (ok) {
        LifecastBridge.send(a_prefix + "-get", {});
      }
    });

    render();
    return section;
  }

  keySection("actor-key", "Actor panel key", "Opens and closes the skin and body panel in the game world.",
    "the actor panel key", "F10");
  const npcKey = keySection("npc-key", "Character editor key",
    "Opens the character editor on the NPC under the crosshair. With the console open, on the one selected in it.",
    "the character editor key", "F11");

  function withoutNpc() {
    if (document.documentElement.classList.contains("lifecast-vr")) {
      npcKey.remove();
    }
  }
  document.addEventListener("lifecast-vr", withoutNpc);
  withoutNpc();
})();
