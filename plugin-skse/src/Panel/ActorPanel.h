// ActorPanel.h
// Lifecast
//
// The panel for the skin and the body of one character at a time - the player
// or a follower - opened from the game world, outside any menu of the game.
// The editor of RaceMenu is not involved: this is a second use of the same
// page and the same backends, behind its own bridge messages
// (Panel/ActorProtocol.h) and the nucleus of 1.7 E6 (Core/ActorSkin.h and the
// body presets of Core/ObodyLink.h).
//
// OPENING. A key read by the DLL, with its modifiers (Panel/ActorKey.h, chosen
// in Settings; F10 alone by default) and, as a reserve, a console command - a command
// of the game's table that the DLL takes over; which one is in the log. It
// does not open with another menu of the game open (the game is paused, or one
// of the menus below is up), with the RaceSex Menu open, or without a game.
// With any modifier more or less than the chosen ones the key neither opens
// nor closes it, and is the game's (D340, D365).
// It closes by the same key, by the page's button ("actor-close") - the Esc
// does not reach the page - and by losing its cause.
//
// THE CHARACTER. The one under the crosshair, if it is a follower (a player
// teammate, or in CurrentFollowerFaction, 0x0005C84E) that is unique and has a
// name; otherwise the player. A refusal (a generic NPC under the crosshair) is
// told to the page and the log, with the reason. The page also gets the list
// of the followers loaded now plus the player, and picks from it.
//
// WHILE OPEN, the world is paused, and the character does not move:
//   - pause: Prisma's Focus pause argument and Magelight's UI mode pause flag,
//     asked of the backend (Backend::SetWorldPause). The SKSE Menu Framework
//     does not pause (measured, 1.7 E8): there the Lifecast raises
//     UI::numPausesGame itself and lowers it when it closes - INFERRED to be
//     enough, measured at the actor panel's own bench;
//   - the character is frozen as Edit/Freeze freezes the player, for any
//     actor (the graph, the controller, the AI, the blink);
//   - the keyboard of the game does nothing: an input sink prepended on the
//     game's input zeroes the value of every key press while the panel is open
//     (a key release is left alone, so nothing is left held). Not "stop" - a
//     stopped chain would also take the mouse from the page's backend. The
//     page's own text input does not use this path on Prisma (it reads the
//     window), and the page has no text field by decision (D336);
//   - the camera and the light are the world's.
// Everything is let go when the panel closes, and when its cause is lost: the
// character unloaded or dead, a game loading, another menu of the game
// opening over it.

#pragma once

namespace Lifecast::Panel::ActorPanel
{
	// Reads the setting, prepends the input sink, registers the menu sink, the
	// bridge handlers and the console command. Call once, at kDataLoaded,
	// after Panel::Choose() found a backend. Safe to call twice.
	void Install();

	// Puts the panel's input sink first among the game's, on the game thread, outside the
	// input notification. Posts a task; safe from any thread. a_why must outlive the call
	// (a literal).
	void EnsureInputSinkFirst(const char* a_why);

	bool IsOpen();

	// Opens the panel on the character under the crosshair (or the player).
	// a_why goes to the log. Does nothing, with a log line, when it cannot.
	void Open(const char* a_why);

	// Releases everything. Safe at any time, from the game thread.
	void Close(const char* a_why);
}
