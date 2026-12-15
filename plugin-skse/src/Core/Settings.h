// Settings.h
// Lifecast
//
// The panel's preferences, kept across games in a file of their own.
//
// There is no MCM: what the player sets for the panel is set in the panel.
// This module keeps those values on disk, and is the only place in the
// Lifecast that writes a state of its own to disk.
//
// WHERE. Data\SKSE\Plugins\Lifecast\settings.json, written by the game at the
// moment the player changes something - never shipped with the mod. A file
// in the package would be replaced by every update of the mod, taking the
// player's choices with it; and a file the game rewrites cannot live in a
// folder the project versions. Nothing is read from anywhere else: the
// defaults are in the code below.
//
// WHAT CAN GO WRONG, and what happens - the point of this module more than
// any one value it keeps:
//
//   no file (first run, or deleted)  every value is its default
//   a file that is not JSON, or not
//   an object                        every value is its default; the file is
//                                    left as it is until the player changes
//                                    something, and then replaced
//   a value of the wrong type, or
//   outside what the key accepts     that value is its default, the others
//                                    are kept
//   a key this version does not know ignored, and dropped at the next write
//   the write fails                  the value stays in memory for this game,
//                                    and the log says so
//
// Each of these is one log line, and none of them stops the panel.
//
// The write goes to a temporary file in the same folder, renamed over the
// real one, so a reader never meets half a file.
//
// Messages (see Panel/Bridge.h for the envelope):
//
//   page -> dll  "settings-get"  {}
//   dll -> page  "settings"      { "<key>": value, ... }   every key, always
//   page -> dll  "settings-set"  { "key": text, "value": any }
//
// A "settings-set" is always answered with "settings": the page ends showing
// what the DLL kept, whether it took the value or refused it.
//
// THE KEYS (1.0):
//
//   presetsSort   "name" | "time"      how the preset list is ordered; "name"
//   panelScale    number, 0.8 to 2.5   the panel's size (--panel-scale);
//                                      panel.js's own SCALE_MIN/SCALE_MAX
//   sectionsOpen  object, key -> bool  which sections the player left open;
//                                      an object because the set of keys
//                                      grows with what mounts that session -
//                                      a section this version does not build
//                                      keeps its saved bit unread, not lost
//
// THE KEYS (1.5):
//
//   backend       "auto" | "prisma"    which web UI framework draws the panel
//                 | "magelight"        (Panel/Panel.h); "auto". Read once at
//                 | "meridian" | "smf" kDataLoaded: a change takes effect at
//                                      the next game start. The panel offers
//                                      no control for it - it is set by
//                                      writing the file, e.g. the line
//                                          "backend": "meridian"
//
//   smfInput      "all" | "hybrid"     the SKSE Menu Framework view's input
//                                      form (Panel/SmfBackend.h); "all". Read
//                                      when the view opens; the view itself
//                                      offers the switch (1.6 E2, temporary)
//
// THE KEYS (1.7):
//
//   actorPanelKey        a DirectInput   the key that opens the actor panel
//                        scan code       (Panel/ActorPanel.h); 68, F10
//   actorPanelModifiers  0 to 7          what must be held with it: 1 Shift,
//                                        2 Ctrl, 4 Alt, added up; 0. A file
//                                        without it is the key alone, as
//                                        before. The two are judged as a pair
//                                        (Panel/ActorProtocol.h, JudgeKey) and
//                                        only set together, through
//                                        Panel/ActorKey.h: a settings-set for
//                                        either is refused
//   npcEditorKey         a DirectInput   the key that opens the editor over
//                        scan code       the NPC under the crosshair, or with
//                                        the console open the one selected
//                                        in it (D389, D391, D440,
//                                        Edit/Npc.h); 87, F11. Set with its
//                                        pair through Panel/ActorKey.h
//   npcEditorModifiers   0 to 7          as actorPanelModifiers; 0. Never
//                                        the same pair as the actor panel's
//
// THE KEYS (1.8.1):
//
//   cursorSpeed   number, 0.25 to 3.00   the speed of the cursor on the page,
//                 in steps of 0.05       times the game's own (D454, D455,
//                                        Panel/Cursor.h); 1.00, the speed of
//                                        RaceMenu's and the menus' cursor.
//                                        Applied at once. Not in the Skyrim
//                                        VR DLL (the pointer there is the
//                                        laser)

#pragma once

namespace Lifecast::Core::Settings
{
	inline constexpr auto kFolder = "Data\\SKSE\\Plugins\\Lifecast";
	inline constexpr auto kFile = "settings.json";

	// Reads the file and registers the bridge handlers. Call once, at
	// kDataLoaded. Safe to call twice.
	void Install();

	// The "backend" key: "auto", "prisma", "magelight", "meridian" or "smf". "auto"
	// before Install() has read the file.
	std::string Backend();

	// The "smfInput" key: "all" or "hybrid" (Panel/SmfBackend.h). "all" before
	// Install() has read the file.
	std::string SmfInput();

	// The "panelScale" key, 0.8 to 2.5. 1 before Install() has read the file.
	double PanelScale();

	// The "cursorSpeed" key, 0.25 to 3.00 (Panel/Cursor.h). 1 before Install()
	// has read the file, and always in the Skyrim VR DLL.
	double CursorSpeed();

	// The "actorPanelKey" key: the DirectInput scan code that opens the actor
	// panel (Panel/ActorPanel.h). F10 before Install() has read the file.
	int ActorPanelKey();

	// The "actorPanelModifiers" key: 1 Shift, 2 Ctrl, 4 Alt. 0 before Install()
	// has read the file.
	int ActorPanelModifiers();

	// Keeps both, in one write, and tells the page. The pair must have been
	// judged already. False: it could not be written, and holds for this game
	// only. Game thread.
	bool SetActorPanelKey(int a_dik, int a_modifiers);

	// D389, D391: the "npcEditorKey" and "npcEditorModifiers" keys - the key
	// that opens the editor over the NPC under the crosshair, or with the
	// console open the one selected in it (Edit/Npc, D440). F11 with none by default; judged like the actor
	// panel's pair, and never the same pair as it. Set together, through
	// Panel/ActorKey.h ("npc-key-*"), from the Settings of every backend.
	int NpcEditorKey();
	int NpcEditorModifiers();

	// Keeps both, in one write, and tells the page. Judged already. False: it
	// could not be written, and holds for this game only. Game thread.
	bool SetNpcEditorKey(int a_dik, int a_modifiers);
}
