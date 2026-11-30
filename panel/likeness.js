// likeness.js
// Lifecast - the Likeness section: a description in words, a preset out.
//
// The Likeness is another mod. It reads what is typed here and writes a preset
// into the presets folder; this page shows what it understood, and then either
// shows the preset on the twin of the comparison ("Preview", on the twin and
// never on the character) or applies it ("Apply", the same load as the Presets
// section). The page decides nothing about the preset: it shows the DLL's
// answer, and the section is not in the page at all until the DLL says the
// Likeness is ready (no empty section, no disabled one - like OBody's).
//
// The Likeness also has settings of its own. They are drawn in Settings from the
// schema the DLL sends (bool, int, float, enum, text, secret) and are written
// back one value per message, into the Likeness's own file - never into the
// Lifecast's settings (settings.js). A secret has no value on this page: the
// field is cleared the moment it is sent, and what shows is "set" or "unset".
//
// With a Likeness that answers its API version 3 ("full"), the section has the
// controls of the Likeness's own panel too: Parse turns the description into a
// spec, shown in a field that can be edited; "Generate from spec" sends that
// text; each head part with more than one candidate has a Next. The result is
// drawn by the sections the Likeness sends, in its order and with its titles.
// Undo is the Lifecast's: a stack of the ok results of this menu session, and
// Refine and Next start from the result shown, not from the last one asked.
//
// A result's preset is a temporary of the Likeness. Once Apply put it on the
// character, "Save preset" opens the Presets section with its name field focused.
//
// The description, every button and the status line are one block that does not
// scroll (D362): only the information under it does. The help line in that block
// says what the button under the pointer or the focus does - a title attribute is
// not drawn by every backend. Preview turns Compare on by itself when it is off.
"use strict";

(() => {
  let ready = false;
  let full = false;       // the Likeness answers Parse, spec and Next
  let running = false;
  let compareOn = false;
  let previewing = "";    // the preset a Preview is out for ("" = none)
  let previewWaits = false;  // it waits for Compare to come on
  let specOpen = false;   // the spec field is shown
  let last = null;        // the result shown: { id, preset, summary, approx, sections }
  let applied = null;     // the preset name on the character, when Apply put it there
  let stack = [];         // the ok results before it, oldest first (Undo)
  const STACK_MAX = 15;
  let section = null;
  let settingsSection = null;
  let settingsSig = "";

  // ----- the section -----------------------------------------------------

  const ui = {};

  function build() {
    section = LifecastControls.section("Likeness", { open: true });
    ui.field = LifecastControls.el("input", "preset-field");
    ui.field.id = "likeness-text";
    ui.field.type = "text";
    ui.field.placeholder = "Describe the character, or what to change";
    ui.field.spellcheck = false;
    ui.field.autocomplete = "off";
    ui.field.maxLength = 1000;

    // A button and its help. The help is on the wrapper: a disabled button takes
    // no pointer, and what Refine is for matters most while it cannot be pressed.
    const act = (into, id, label, help, primary) => {
      const b = LifecastControls.el("button", "panel-button" + (primary ? " is-primary" : ""), label);
      b.id = id;
      b.type = "button";
      b.tabIndex = -1;
      const wrap = LifecastControls.el("span", "likeness-act");
      wrap.dataset.help = help;
      wrap.appendChild(b);
      into.appendChild(wrap);
      return b;
    };

    ui.top = LifecastControls.el("div", "likeness-top");
    const bar = LifecastControls.el("div", "preset-bar");
    ui.generate = act(bar, "likeness-generate", "Generate", "Makes a new character from the description.", true);
    ui.refine = act(bar, "likeness-refine", "Refine",
      "Keeps the result shown and changes only what you write, like \"shorter hair\".");
    ui.random = act(bar, "likeness-random", "Random", "Makes a character at random. No description needed.");
    ui.cancel = act(bar, "likeness-cancel", "Cancel", "Stops the one being made.");

    const actions = LifecastControls.el("div", "preset-bar");
    ui.preview = act(actions, "likeness-preview", "Preview",
      "Shows it on the Compare copy. Your character does not change.");
    ui.apply = act(actions, "likeness-apply", "Apply", "Loads it onto your character.", true);
    ui.undo = act(actions, "likeness-undo", "Undo", "Goes back to the result before this one.");
    // Only once the result shown is on the character: the way to keep it.
    ui.toSave = act(actions, "likeness-to-save", "Save preset",
      "After Apply: goes to the Presets tab, to save it there under a name.");

    ui.help = LifecastControls.el("div", "likeness-help", "");
    ui.status = LifecastControls.el("div", "preset-status", "");
    for (const e of [ui.field, bar, actions, ui.help, ui.status]) {
      ui.top.appendChild(e);
    }

    // The Likeness's own Parse and spec (version 3 only). The field is closed
    // until Parse, or the button beside it, opens it.
    ui.specBox = LifecastControls.el("div", "likeness-spec-box");
    const parseBar = LifecastControls.el("div", "preset-bar");
    ui.parse = act(parseBar, "likeness-parse", "Parse description",
      "Turns the description into a spec you can read and edit below.");
    ui.specToggle = act(parseBar, "likeness-spec-toggle", "Show spec", "Shows or hides the spec field.");
    ui.specFold = LifecastControls.el("div", "likeness-spec-fold");
    ui.spec = LifecastControls.el("textarea", "preset-field likeness-spec");
    ui.spec.id = "likeness-spec";
    ui.spec.spellcheck = false;
    ui.spec.autocomplete = "off";
    ui.spec.placeholder = "Spec (JSON): press Parse description, or write one";
    ui.spec.rows = 8;
    const specBar = LifecastControls.el("div", "preset-bar");
    ui.fromSpec = act(specBar, "likeness-from-spec", "Generate from spec",
      "Makes a preset from the spec as it is in the field.", true);
    ui.notes = LifecastControls.el("ul", "likeness-lines");
    for (const e of [ui.notes, ui.spec, specBar]) {
      ui.specFold.appendChild(e);
    }
    ui.specBox.appendChild(parseBar);
    ui.specBox.appendChild(ui.specFold);

    ui.sections = LifecastControls.el("div", "likeness-sections");
    ui.summary = LifecastControls.el("ul", "likeness-lines");
    ui.approxHead = LifecastControls.el("div", "preset-status", "Estimated or at the limit:");
    ui.approx = LifecastControls.el("ul", "likeness-lines");
    ui.preset = LifecastControls.el("div", "likeness-preset", "");
    ui.info = LifecastControls.el("div", "likeness-info");
    for (const e of [ui.specBox, ui.sections, ui.summary, ui.approxHead, ui.approx, ui.preset]) {
      ui.info.appendChild(e);
    }
    section.body.classList.add("likeness-body");
    section.body.appendChild(ui.top);
    section.body.appendChild(ui.info);

    // The help follows the pointer, the keyboard focus and the controller's ring
    // (a class, pad.js); with none of them on a button it says where to look.
    const helpOf = (el) => {
      const w = el && el.closest ? el.closest("[data-help]") : null;
      return w && section && section.contains(w) ? w.dataset.help : "";
    };
    const help = (text) => {
      ui.help.textContent = text || "Point at a button to see what it does.";
    };
    help("");
    section.body.addEventListener("pointerover", (e) => help(helpOf(e.target)));
    section.body.addEventListener("pointerleave", () => help(helpOf(document.activeElement)));
    section.body.addEventListener("focusin", (e) => help(helpOf(e.target)));
    ui.ring = new MutationObserver((list) => {
      for (const m of list) {
        if (m.target.classList.contains("pad-focus")) {
          help(helpOf(m.target));
        }
      }
    });
    ui.ring.observe(section.body, { subtree: true, attributes: true, attributeFilter: ["class"] });

    // What is scrolled to (the controller's ring does it) must stop under the
    // fixed block, not behind it.
    if (typeof ResizeObserver === "function") {
      ui.size = new ResizeObserver(() => {
        section.body.style.setProperty("--likeness-top", ui.top.offsetHeight + "px");
      });
      ui.size.observe(ui.top);
    }

    const typed = () => ui.field.value.trim() !== "";
    ui.generate.addEventListener("click", () => ask("likeness-generate", { text: ui.field.value }));
    ui.refine.addEventListener("click", () => {
      if (last) {
        ask("likeness-refine", { text: ui.field.value, from: last.id });
      }
    });
    ui.random.addEventListener("click", () => ask("likeness-random", {}));
    ui.parse.addEventListener("click", () => {
      specOpen = true;
      ask("likeness-parse", { text: ui.field.value });
    });
    ui.specToggle.addEventListener("click", () => {
      specOpen = !specOpen;
      render();
    });
    ui.fromSpec.addEventListener("click", () => {
      if (ui.spec.value.trim() !== "") {
        ask("likeness-spec", { spec: ui.spec.value });
      }
    });
    ui.cancel.addEventListener("click", () => LifecastBridge.send("likeness-cancel"));
    ui.field.addEventListener("keydown", (e) => {
      if (e.key === "Enter") {
        e.preventDefault();
        if (typed()) {
          ask("likeness-generate", { text: ui.field.value });
        }
      }
    });
    ui.field.addEventListener("input", render);
    ui.spec.addEventListener("input", render);
    ui.undo.addEventListener("click", () => {
      if (running || stack.length === 0) {
        return;
      }
      show(stack.pop());
      LifecastBridge.send("likeness-undo", { id: last.id });
      say("Back to " + last.preset + ".");
      render();
    });
    ui.preview.addEventListener("click", () => {
      if (!last || previewing) {
        return;
      }
      previewing = last.preset;
      if (compareOn) {
        sendPreview();
      } else {
        // One press: Compare comes on by its own button's path (control.js owns
        // it), and the preset goes to the copy when its answer says it is on.
        previewWaits = true;
        say("Turning Compare on...");
        const asked = { ok: false, why: "" };
        document.dispatchEvent(new CustomEvent("lifecast-compare-on", { detail: asked }));
        if (!asked.ok) {
          endPreview("Not shown: " + reason(asked.why) + ".", "bad");
        }
      }
      render();
    });
    ui.apply.addEventListener("click", () => {
      if (!last) {
        return;
      }
      say("Applying " + last.preset + "...");
      LifecastBridge.send("preset-load", { name: last.preset });
    });

    ui.toSave.addEventListener("click", () => {
      if (!last || applied !== last.preset) {
        return;
      }
      LifecastBridge.send("likeness-to-save", { preset: applied });
      document.dispatchEvent(new CustomEvent("lifecast-show-save"));
    });

    LifecastControls.mount(section, "likeness");
    render();
  }

  function remove() {
    if (section) {
      section.remove();
      section = null;
    }
    running = false;
    previewing = "";
    previewWaits = false;
    specOpen = false;
    last = null;
    applied = null;
    stack = [];
  }

  function endPreview(text, kind) {
    previewing = "";
    previewWaits = false;
    say(text, kind);
    render();
  }

  function sendPreview() {
    previewWaits = false;
    say("Showing it on the second figure...");
    if (!LifecastBridge.send("compare-preview", { name: previewing })) {
      endPreview("No bridge to the game - nothing was done.", "bad");
    }
  }

  // The Likeness's refusal codes, in words.
  const WHY = {
    "empty-text": "there is nothing written to go on",
    "invalid-spec": "the spec is not a JSON object - check its braces and quotes",
    "unknown-id": "the Likeness no longer remembers that result",
    "unknown-slot": "that result has no such head part",
    "no-next": "that head part has no other candidate",
    "not-ready": "the Likeness is not ready",
    "not-supported": "this Likeness cannot do that",
  };

  function reason(why) {
    return typeof why === "string" && why ? WHY[why] || why : "unknown reason";
  }

  function say(text, kind) {
    if (!ui.status) {
      return;
    }
    ui.status.textContent = text;
    ui.status.classList.toggle("is-bad", kind === "bad");
  }

  function ask(type, data) {
    if (running) {
      return;
    }
    if (typeof data.text === "string" && data.text.trim() === "") {
      return; // J1: the button is off; Enter does nothing either
    }
    if (!LifecastBridge.send(type, data)) {
      say("No bridge to the game - nothing was done.", "bad");
      return;
    }
    running = true;
    say("Working...");
    render();
  }

  function lines(list, items) {
    list.replaceChildren();
    for (const t of items) {
      list.appendChild(LifecastControls.el("li", "likeness-line", String(t)));
    }
  }

  // The result by the Likeness's sections (version 3). The "parts" section has
  // a Next for each head part with more than one candidate.
  function drawSections(list) {
    ui.sections.replaceChildren();
    ui.nexts = [];
    for (const s of list) {
      const box = LifecastControls.el("div", "likeness-section-block");
      box.appendChild(LifecastControls.el("div", "likeness-head", String(s.title || s.key || "")));
      const ul = LifecastControls.el("ul", "likeness-lines");
      const tone = ["warn", "bad", "dim", "good"].includes(s.tone) ? " is-" + s.tone : "";
      const lineList = Array.isArray(s.lines) ? s.lines : [];
      const parts = Array.isArray(s.parts) ? s.parts : [];
      const paired = parts.length > 0 && parts.length === lineList.length;
      lineList.forEach((t, i) => {
        const li = LifecastControls.el("li", "likeness-line" + tone);
        li.appendChild(LifecastControls.el("span", "", String(t)));
        if (paired && parts[i].hasNext === true) {
          li.appendChild(nextButton(parts[i].slot, "Next"));
        }
        ul.appendChild(li);
      });
      box.appendChild(ul);
      if (!paired) {
        const withNext = parts.filter((p) => p.hasNext === true);
        if (withNext.length > 0) {
          const bar = LifecastControls.el("div", "preset-bar");
          for (const p of withNext) {
            bar.appendChild(nextButton(p.slot, "Next " + p.slot));
          }
          box.appendChild(bar);
        }
      }
      ui.sections.appendChild(box);
    }
  }

  function nextButton(slot, label) {
    const b = LifecastControls.el("button", "panel-button likeness-next", label);
    b.type = "button";
    b.tabIndex = -1;
    b.dataset.help = "Shows the next candidate for " + slot + ".";
    b.dataset.slot = slot;
    b.addEventListener("click", () => {
      if (last) {
        ask("likeness-next", { from: last.id, slot: slot });
      }
    });
    ui.nexts.push(b);
    return b;
  }

  // Puts a result on screen (a new one, or one Undo brought back).
  function show(result) {
    last = result;
    if (!result) {
      ui.sections.replaceChildren();
      ui.nexts = [];
      lines(ui.summary, []);
      lines(ui.approx, []);
      ui.preset.textContent = "";
      return;
    }
    drawSections(result.sections);
    lines(ui.summary, result.summary);
    lines(ui.approx, result.approx);
    ui.preset.textContent = "Preset: " + result.preset;
  }

  function render() {
    if (!section) {
      return;
    }
    const typed = ui.field.value.trim() !== "";
    ui.generate.disabled = running || !typed;
    ui.random.disabled = running;
    ui.refine.disabled = running || !typed || !last;
    ui.cancel.hidden = ui.cancel.parentNode.hidden = !running;
    ui.specBox.hidden = !full;
    ui.specFold.hidden = !specOpen;
    ui.specToggle.textContent = specOpen ? "Hide spec" : "Show spec";
    ui.parse.disabled = running || !typed;
    ui.fromSpec.disabled = running || ui.spec.value.trim() === "";
    const has = !!last;
    const bySections = has && last.sections.length > 0;
    ui.sections.hidden = !bySections;
    ui.summary.hidden = !has || bySections || last.summary.length === 0;
    ui.approxHead.hidden = ui.approx.hidden = !has || last.approx.length === 0;
    ui.preset.hidden = !has;
    ui.preview.disabled = running || !has || previewing !== "";
    ui.apply.disabled = running || !has;
    ui.toSave.disabled = running || !has || applied !== last.preset;
    ui.undo.disabled = running || !has || stack.length === 0;
    for (const b of ui.nexts || []) {
      b.disabled = running || !has;
    }
    document.dispatchEvent(new CustomEvent("lifecast-pad-refresh"));
  }

  // 6b, Magelight only: the Likeness's own key, as the DLL reads it from the
  // Likeness (a DirectInput scancode; 0 = this page is not its host). The page
  // sees it as KeyboardEvent.code, which names the physical key and so does
  // not change with NumLock (Numpad2 is "Numpad2" lit or not).
  const DIK = {
    1: "Escape", 2: "Digit1", 3: "Digit2", 4: "Digit3", 5: "Digit4", 6: "Digit5", 7: "Digit6", 8: "Digit7",
    9: "Digit8", 10: "Digit9", 11: "Digit0", 16: "KeyQ", 17: "KeyW", 18: "KeyE", 19: "KeyR", 20: "KeyT",
    21: "KeyY", 22: "KeyU", 23: "KeyI", 24: "KeyO", 25: "KeyP", 30: "KeyA", 31: "KeyS", 32: "KeyD",
    33: "KeyF", 34: "KeyG", 35: "KeyH", 36: "KeyJ", 37: "KeyK", 38: "KeyL", 44: "KeyZ", 45: "KeyX",
    46: "KeyC", 47: "KeyV", 48: "KeyB", 49: "KeyN", 50: "KeyM", 55: "NumpadMultiply", 59: "F1", 60: "F2",
    61: "F3", 62: "F4", 63: "F5", 64: "F6", 65: "F7", 66: "F8", 67: "F9", 68: "F10", 71: "Numpad7",
    72: "Numpad8", 73: "Numpad9", 74: "NumpadSubtract", 75: "Numpad4", 76: "Numpad5", 77: "Numpad6",
    78: "NumpadAdd", 79: "Numpad1", 80: "Numpad2", 81: "Numpad3", 82: "Numpad0", 83: "NumpadDecimal",
    87: "F11", 88: "F12", 156: "NumpadEnter", 181: "NumpadDivide", 199: "Home", 200: "ArrowUp",
    201: "PageUp", 203: "ArrowLeft", 205: "ArrowRight", 207: "End", 208: "ArrowDown", 209: "PageDown",
    210: "Insert", 211: "Delete",
  };
  let hotkeyCode = "";

  window.addEventListener(
    "keydown",
    (e) => {
      if (!hotkeyCode || !ready || !section || e.repeat || e.code !== hotkeyCode) {
        return;
      }
      if (LifecastBridge.backend() !== "magelight" || e.ctrlKey || e.altKey || e.metaKey) {
        return;
      }
      const t = e.target;
      if (t && (t.tagName === "INPUT" || t.tagName === "TEXTAREA" || t.isContentEditable)) {
        return; // typing: a numpad digit is a digit there
      }
      e.preventDefault();
      LifecastBridge.send("likeness-key", { code: e.code });
      showSection();
    },
    true
  );

  function showSection() {
    if (!section) {
      return;
    }
    document.dispatchEvent(new CustomEvent("lifecast-show-region", { detail: { cat: "Likeness", key: "likeness" } }));
    setTimeout(() => ui.field && ui.field.focus(), 80);
  }

  LifecastBridge.on("likeness", (data) => {
    hotkeyCode = (data && typeof data.hotkey === "number" && DIK[data.hotkey]) || "";
    ready = !!(data && data.ready === true);
    full = ready && !!(data && data.full === true);
    if (!ready) {
      remove();
      return;
    }
    if (!section) {
      build();
      LifecastBridge.send("likeness-settings-get");
    }
    render();
  });

  // The Likeness's own hotkey, while this panel is up (the DLL is its host).
  LifecastBridge.on("likeness-show", () => {
    showSection();
  });

  LifecastBridge.on("likeness-result", (data) => {
    running = false;
    if (!section || !data) {
      return;
    }
    if (data.ok === true && typeof data.preset === "string" && data.preset !== "") {
      const result = {
        id: typeof data.id === "number" ? data.id : 0,
        preset: data.preset,
        summary: Array.isArray(data.summary) ? data.summary : [],
        approx: Array.isArray(data.approx) ? data.approx : [],
        sections: Array.isArray(data.sections) ? data.sections : [],
      };
      if (last) {
        stack.push(last);
      }
      // The Likeness reuses a small ring of file names: a result whose file
      // this one just wrote over cannot be gone back to.
      stack = stack.filter((r) => r.preset !== result.preset).slice(-STACK_MAX);
      if (applied === result.preset) {
        applied = null; // the file is another result now, not what was applied
      }
      show(result);
      say("Done" + (typeof data.ms === "number" && data.ms > 0 ? " in " + data.ms + " ms" : "") + ".");
    } else {
      say("Not done: " + reason(data.why) + ".", "bad");
    }
    render();
  });

  // Parse (version 3): the spec as text, into the field; nothing was written.
  LifecastBridge.on("likeness-parsed", (data) => {
    running = false;
    if (!section || !data) {
      return;
    }
    if (data.ok === true && typeof data.spec === "string") {
      ui.spec.value = data.spec;
      lines(ui.notes, Array.isArray(data.notes) ? data.notes : []);
      say("Parsed (" + (data.mode || "?") + "). Read or edit the spec, then Generate from spec.");
    } else {
      lines(ui.notes, []);
      say("Not parsed: " + reason(data.why) + ". The spec field was not changed.", "bad");
    }
    render();
  });

  // J2: the editor closed. The Likeness deletes the files it wrote in that menu
  // session, so nothing shown here can be previewed, applied or built on any
  // more. presets.js owns "menu-closed" (one handler per type) and repeats it.
  document.addEventListener("lifecast-menu-closed", () => {
    if (!section) {
      return;
    }
    stack = [];
    applied = null;
    previewing = "";
    previewWaits = false;
    show(null);
    say("");
    render();
  });

  LifecastBridge.on("compare-previewed", (data) => {
    if (!section || !data) {
      return;
    }
    if (data.ok === true) {
      endPreview("On the second figure: " + data.name + "." + (data.note ? " " + data.note : ""));
    } else {
      endPreview("Not shown: " + reason(data.why) + ".", "bad");
    }
  });

  // presets.js owns "preset-loaded" (one handler per type) and repeats it here.
  document.addEventListener("lifecast-preset-loaded", (e) => {
    const data = e.detail;
    if (!section || !last || !data) {
      return;
    }
    if (data.ok) {
      applied = data.name; // any load replaces the whole character
    }
    if (data.name === last.preset) {
      if (data.ok) {
        say("Applied " + data.name + ".");
      } else {
        say("Not applied: " + (data.why || "unknown reason") + ".", "bad");
      }
    }
    render();
  });

  document.addEventListener("lifecast-compare", (e) => {
    compareOn = !!(e.detail && e.detail.on);
    if (!section || !previewWaits) {
      return;
    }
    if (compareOn) {
      sendPreview();
    } else {
      endPreview("Not shown: " + reason((e.detail && e.detail.why) || "Compare did not turn on") + ".", "bad");
    }
  });

  // ----- the settings, drawn by schema -------------------------------------

  function removeSettings() {
    if (settingsSection) {
      settingsSection.remove();
      settingsSection = null;
      settingsSig = "";
    }
  }

  function note(row, text) {
    row.note.textContent = text || "";
  }

  function rowFor(entry, value) {
    const row = LifecastControls.el("div", "likeness-setting");
    row.dataset.key = entry.key;
    row.appendChild(LifecastControls.el("span", "slider-name", entry.label));
    const box = LifecastControls.el("div", "likeness-setting-control");
    row.note = LifecastControls.el("span", "delegate-note", "");
    const send = (v) => LifecastBridge.send("likeness-settings-set", { key: entry.key, value: v });

    if (entry.type === "bool") {
      const b = LifecastControls.el("button", "panel-button", "");
      b.type = "button";
      b.tabIndex = -1;
      const show = (on) => {
        b.textContent = on ? "On" : "Off";
        b.setAttribute("aria-pressed", on ? "true" : "false");
        b.classList.toggle("is-on", on);
      };
      show(value === true);
      b.addEventListener("click", () => send(b.getAttribute("aria-pressed") !== "true"));
      row.update = (v) => show(v === true);
      box.appendChild(b);
    } else if (entry.type === "enum") {
      const buttons = entry.options.map((o) => {
        const b = LifecastControls.el("button", "panel-button", o);
        b.type = "button";
        b.tabIndex = -1;
        b.addEventListener("click", () => send(o));
        box.appendChild(b);
        return [o, b];
      });
      row.update = (v) => buttons.forEach(([o, b]) => b.classList.toggle("is-on", o === v));
    } else if (entry.type === "secret") {
      const field = LifecastControls.el("input", "preset-field likeness-secret");
      field.type = "text";  // masked by the CSS: keyboard.js corrects text fields only
      field.spellcheck = false;
      field.autocomplete = "off";
      field.placeholder = "New value";
      const state = LifecastControls.el("span", "delegate-note", "");
      const save = LifecastControls.el("button", "panel-button", "Save");
      const clear = LifecastControls.el("button", "panel-button", "Clear");
      for (const b of [save, clear]) {
        b.type = "button";
        b.tabIndex = -1;
      }
      const sendSecret = (text) => {
        LifecastBridge.send("likeness-secret-set", { key: entry.key, value: text });
        field.value = "";
      };
      save.addEventListener("click", () => {
        if (field.value !== "") {
          sendSecret(field.value);
        }
      });
      field.addEventListener("keydown", (e) => {
        if (e.key === "Enter" && field.value !== "") {
          e.preventDefault();
          sendSecret(field.value);
        }
      });
      clear.addEventListener("click", () => sendSecret(""));
      row.update = (v) => {
        state.textContent = v === "set" ? "set" : "unset";
      };
      box.appendChild(field);
      box.appendChild(state);
      box.appendChild(save);
      box.appendChild(clear);
    } else {
      // int, float, text: one field, written when it is left or Enter is pressed.
      const field = LifecastControls.el("input", "preset-field");
      field.type = "text";
      field.spellcheck = false;
      field.autocomplete = "off";
      const commit = () => {
        let v = field.value;
        if (entry.type === "int" || entry.type === "float") {
          const n = Number(v.trim());
          const good = v.trim() !== "" && Number.isFinite(n) && (entry.type === "float" || Number.isInteger(n));
          if (!good) {
            note(row, entry.type === "int" ? "A whole number, please." : "A number, please.");
            field.value = field.dataset.shown || "";
            return;
          }
          v = n;
        }
        note(row, "");
        if (v !== field.dataset.shown && String(v) !== field.dataset.shown) {
          send(v);
        }
      };
      field.addEventListener("change", commit);
      field.addEventListener("keydown", (e) => {
        if (e.key === "Enter") {
          e.preventDefault();
          commit();
        }
      });
      row.update = (v) => {
        field.dataset.shown = v === undefined || v === null ? "" : String(v);
        if (document.activeElement !== field) {
          field.value = field.dataset.shown;
        }
      };
      box.appendChild(field);
    }
    row.appendChild(box);
    row.appendChild(row.note);
    row.update(value);
    return row;
  }

  LifecastBridge.on("likeness-settings", (data) => {
    const schema = data && data.ready === true && Array.isArray(data.schema) ? data.schema : [];
    if (schema.length === 0) {
      removeSettings();
      return;
    }
    const values = data.values && typeof data.values === "object" ? data.values : {};
    const sig = JSON.stringify(schema);
    if (!settingsSection || sig !== settingsSig) {
      removeSettings();
      settingsSection = LifecastControls.section("Likeness");
      for (const entry of schema) {
        settingsSection.body.appendChild(rowFor(entry, values[entry.key]));
      }
      settingsSig = sig;
      LifecastControls.mount(settingsSection, "debug:likeness");
      return;
    }
    for (const row of settingsSection.body.querySelectorAll(".likeness-setting")) {
      row.update(values[row.dataset.key]);
    }
  });

  LifecastBridge.whenAttached((ok) => {
    if (ok) {
      LifecastBridge.send("likeness-get");
    }
  });
})();
