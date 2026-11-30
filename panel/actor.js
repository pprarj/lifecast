// actor.js
// Lifecast - the actor panel: skin and body of the player or a follower,
// opened in the world (Panel/ActorPanel in the DLL, D336).
//
// The DLL opens it with its own key and says so with "actor" ({ open: true,
// ... the whole state }), again after every change, and ends it with
// "actor-closed". While it is open this module is the only thing on screen
// (body.actor-mode, actor.css): the editor's panel, stage and control bar are
// hidden. The Esc key does not reach the page, so the way out is the Close
// button (and the open key, which the DLL listens to).
//
// There is no text field here on purpose: Prisma lets a third party's hotkey
// through while a field is active, and the search waits for a later version.
//
// Messages to the DLL: actor-get, actor-pick, actor-skin-set,
// actor-skin-remove, actor-body-set, actor-body-undo, actor-close. The page
// shows what the DLL last said, never what a click asked for.
"use strict";

(() => {
  const root = document.createElement("aside");
  root.id = "actor-panel";
  root.className = "actor-panel";
  root.hidden = true;
  document.body.appendChild(root);

  let state = null;
  let lastResult = null;

  function el(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) {
      e.className = cls;
    }
    if (text !== undefined) {
      e.textContent = text;
    }
    return e;
  }

  function button(label, onClick, opts) {
    const b = el("button", "panel-button" + (opts && opts.primary ? " is-primary" : ""), label);
    b.type = "button";
    if (opts && opts.disabled) {
      b.disabled = true;
    }
    b.addEventListener("click", onClick);
    return b;
  }

  function row(label, selected, disabled, onClick) {
    const r = el("button", "actor-row" + (selected ? " is-selected" : ""), label);
    r.type = "button";
    r.disabled = !!disabled;
    r.addEventListener("click", onClick);
    return r;
  }

  function section(title) {
    const s = el("section", "actor-section");
    s.appendChild(el("h2", "actor-section-title", title));
    return s;
  }

  const SKIN_STATES = {
    entry: "Skin: from the catalog",
    custom: "Skin: custom (not in the catalog)",
    "no-skee": "Skin: not available (the skin system is not ready)",
    default: "Skin: the original",
  };

  function render() {
    root.textContent = "";
    if (!state || !state.open) {
      return;
    }
    const head = el("header", "actor-head");
    head.appendChild(el("h1", "panel-title", "Character"));
    head.appendChild(button("Close", () => LifecastBridge.send("actor-close"), { primary: true }));
    root.appendChild(head);

    if (state.refusal) {
      root.appendChild(el("p", "actor-note is-warn", state.refusal));
    }

    const who = section("Who");
    const targetId = state.target ? state.target.id : "";
    (state.actors || []).forEach((a) => {
      const label = (a.name || "(no name)") + (a.player ? " (you)" : "");
      who.appendChild(
        row(label, a.id === targetId, !a.ok, () => {
          if (a.id !== targetId) {
            LifecastBridge.send("actor-pick", { id: a.id });
          }
        })
      );
      if (!a.ok && a.why) {
        who.appendChild(el("p", "actor-note", a.why));
      }
    });
    root.appendChild(who);

    if (state.target) {
      const t = state.target;
      root.appendChild(el("p", "actor-note", (t.race || "") + ", " + (t.female ? "female" : "male")));

      const skin = state.skin || { state: "default", id: "", list: [] };
      const sec = section("Skin");
      sec.appendChild(el("p", "actor-line", SKIN_STATES[skin.state] || SKIN_STATES.default));
      const skeeOk = skin.state !== "no-skee";
      sec.appendChild(
        button("Remove skin", () => LifecastBridge.send("actor-skin-remove"), {
          disabled: !skeeOk || skin.state === "default",
        })
      );
      const list = el("div", "actor-list");
      (skin.list || []).forEach((s) => {
        const on = skin.state === "entry" && s.id === skin.id;
        list.appendChild(
          row(s.name, on, !skeeOk, () => {
            if (!on) {
              LifecastBridge.send("actor-skin-set", { id: s.id });
            }
          })
        );
      });
      if (!(skin.list || []).length) {
        list.appendChild(el("p", "actor-note", "No skin in the catalog fits this character."));
      }
      sec.appendChild(list);
      root.appendChild(sec);

      // Without OBody the section does not exist (D007); "ready" false hides
      // the controls with it.
      const body = state.body;
      if (body && body.ready) {
        const bs = section("Body");
        bs.appendChild(el("p", "actor-line", "Body: " + (body.current || "none")));
        bs.appendChild(button("Undo body", () => LifecastBridge.send("actor-body-undo")));
        const bl = el("div", "actor-list");
        (body.presets || []).forEach((p) => {
          const on = p === body.current;
          bl.appendChild(
            row(p, on, false, () => {
              if (!on) {
                LifecastBridge.send("actor-body-set", { name: p });
              }
            })
          );
        });
        bs.appendChild(bl);
        root.appendChild(bs);
      }
    }

    if (lastResult && lastResult.why) {
      root.appendChild(el("p", "actor-note" + (lastResult.ok ? "" : " is-warn"), lastResult.why));
    }
  }

  function show(on) {
    root.hidden = !on;
    document.body.classList.toggle("actor-mode", on);
  }

  LifecastBridge.on("actor", (data) => {
    if (!data || !data.open) {
      return;
    }
    state = data;
    show(true);
    render();
  });

  LifecastBridge.on("actor-result", (data) => {
    lastResult = data || null;
    render();
  });

  LifecastBridge.on("actor-closed", () => {
    state = null;
    lastResult = null;
    show(false);
    render();
  });
})();
