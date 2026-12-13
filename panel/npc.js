// npc.js
// Lifecast - the editor over an NPC (D389).
//
// The DLL says with "npc-state" whether this menu session edits an NPC. In
// that mode the page hides what only the player has - race and sex, Likeness,
// Compare, tints, light, the swap to RaceMenu and the name field (the
// sections among them are named in groups.js; the camera bar stays, with what
// goes around an NPC, D442 in stage.js) - and shows a bar with the NPC's name, a notice when the NPC
// is generic, and its own Cancel and Finish. The DLL refuses those messages on
// its own as well ("npc-refused"). The first edit asks nothing (D390): the
// notes stay in the bar, with no button of their own. When the DLL finds that
// this face cannot be reshaped (D392), the rows that would do it are greyed
// and the bar says so in one line.
//
// D416: the bar lives INSIDE the toolbar, in the place of the name and the
// player's Finish, so it follows the toolbar wherever the belt puts it (wide
// or narrow). The state is asked for only once the bridge is attached, like
// every other module: a message the DLL delivers before that is lost. And the
// page says back to the DLL what it applied ("npc-applied"), since nothing
// else in the log can tell what the page drew.
"use strict";

(() => {
  const TEXT = {
    generic: "This is a generic character: there are others like it, and your changes are lost when it respawns.",
    sharedFace: "This character takes its face from another one. Only this character is changed.",
  };

  const body = document.body;
  const panel = document.getElementById("panel");
  const toolbar = document.getElementById("toolbar");
  if (!panel || !toolbar) {
    console.error("[npc] the panel or its toolbar is missing");
    return;
  }

  const el = (tag, cls, text) => {
    const e = document.createElement(tag);
    if (cls) {
      e.className = cls;
    }
    if (text !== undefined) {
      e.textContent = text;
    }
    return e;
  };

  // The bar: who is edited, what to know, and the two ways out.
  const bar = el("div", "npc-bar");
  bar.id = "npc-bar";
  bar.hidden = true;
  const who = el("span", "npc-who", "");
  const notes = el("div", "npc-notes");
  const notice = el("p", "npc-notice", "");
  notice.hidden = true;
  const note = el("p", "npc-note", "");
  note.hidden = true;
  notes.append(notice, note);
  const cancel = el("button", "panel-button", "Cancel");
  cancel.type = "button";
  cancel.id = "npc-cancel";
  const finish = el("button", "panel-button is-primary", "Finish");
  finish.type = "button";
  finish.id = "npc-finish";
  const buttons = el("div", "npc-buttons");
  buttons.append(cancel, finish);
  bar.append(who, buttons, notes);
  toolbar.appendChild(bar);

  let on = false;
  let leaving = false;

  // Whether an element is drawn inside the window and a click at its centre
  // reaches it - what "the bar is there" means to the player.
  const reachable = (e) => {
    const r = e.getBoundingClientRect();
    if (r.width <= 0 || r.height <= 0 || r.left < 0 || r.top < 0 ||
        r.right > window.innerWidth + 0.5 || r.bottom > window.innerHeight + 0.5) {
      return false;
    }
    const hit = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return !!hit && (hit === e || e.contains(hit));
  };

  // D416: what the page applied, measured once the handlers of this turn
  // (the belt's fit among them) have run.
  const report = (why) => {
    setTimeout(() => {
      LifecastBridge.send("npc-applied", {
        why: why,
        mode: body.classList.contains("npc-mode") ? "npc" : "player",
        bar: !bar.hidden && reachable(bar),
        cancel: on && reachable(cancel),
        finish: on && reachable(finish),
        narrow: document.documentElement.hasAttribute("data-belt-narrow"),
        tabs: typeof LifecastBelt === "object" && LifecastBelt ? LifecastBelt.counts().filter((c) => c.shown).map((c) => c.name + " " + c.n).join(", ") : "",
      });
    }, 0);
  };

  // What the player alone has, by the button text the page gives it.
  const hideByText = (hidden) => {
    document.querySelectorAll("button").forEach((b) => {
      if (b.textContent === "Compare") {
        b.classList.toggle("npc-hidden", hidden);
      }
    });
  };

  const setOn = (data) => {
    on = !!(data && data.on);
    leaving = false;
    body.classList.toggle("npc-mode", on);
    bar.hidden = !on;
    hideByText(on);
    document.dispatchEvent(new CustomEvent("lifecast-npc-mode", { detail: { ref: on ? data.ref || "?" : "" } }));
    LifecastControls.lockShape(on && data.shape === false);
    cancel.disabled = false;
    finish.disabled = false;
    note.hidden = true;
    // The belt measures the name field to choose wide or narrow; the field
    // comes and goes with this mode, so the belt measures again.
    window.dispatchEvent(new Event("resize"));
    if (!on) {
      report("npc-state");
      return;
    }
    who.textContent = "Editing " + (data.name || "a character") + " (" + (data.ref || "?") + ")";
    const lines = [];
    if (data.generic) {
      lines.push(TEXT.generic);
    }
    if (data.sharedFace) {
      lines.push(TEXT.sharedFace);
    }
    if (data.shape === false && data.shapeWhy) {
      lines.push(data.shapeWhy);
    }
    notice.textContent = lines.join(" ");
    notice.hidden = lines.length === 0;
    report("npc-state");
  };

  const leave = (type) => {
    if (leaving) {
      return;
    }
    leaving = true;
    cancel.disabled = true;
    finish.disabled = true;
    LifecastBridge.send(type);
  };

  cancel.addEventListener("click", () => leave("npc-cancel"));
  finish.addEventListener("click", () => leave("npc-finish"));

  LifecastBridge.on("npc-state", setOn);
  // The DLL sends "npc-state" again before every refusal (D416), so a page
  // that missed the mode gets it here; finish.js hears the refusal too, and
  // a player's Finish that was refused stops saying "Closing...".
  LifecastBridge.on("npc-refused", (data) => {
    const type = data && data.type ? String(data.type) : "";
    note.textContent = "Not available for this character" + (type ? " (" + type + ")" : "") + ".";
    note.hidden = false;
    document.dispatchEvent(new CustomEvent("lifecast-npc-refused", { detail: { type: type } }));
    report("npc-refused " + type);
  });

  LifecastBridge.whenAttached((ok) => {
    if (ok) {
      LifecastBridge.send("npc-get");
    }
  });
})();
