// Freeze.h
// Lifecast - stops the edited character where it stands, and plays a pose.
//
// Freeze is not one flag. The animation graph's update bit is cleared, the
// controller is made unpushable and stops recording hits, the AI is turned
// off, the actor stops moving, and the face's blink timer is pinned at its
// maximum (without that last step the face keeps blinking). Every value is
// saved before it is touched, and undoing puts back only what was true
// before - restoring a bit that was already off would switch on something
// nobody asked for.
//
// The freeze never outlives its cause: it is undone when the button is
// pressed again, when a pose is played, when the RaceSex Menu closes, and
// when a game is loaded or started.
//
// An NPC is the other way round (D449). The editor pauses the game, and with
// the game paused the engine moves the player alone: an NPC stands still with
// no freeze of ours. "on" is true for them when the editor opens, and turning
// it off lets them loose: their animation is stepped from here, once a frame,
// where they stand, until it is turned on again or the editor closes. Nothing
// of the list above is touched. The first steps are measured: if no bone
// moves, the steps stop, and "still" tells the page to put the controls away
// until the editor is opened again.
//
// Pose is Actor::NotifyAnimationGraph with an event name. The
// graph answers true or false; the page is told which, because an event the
// graph refuses must not look like one that worked.
//
// Messages (see Panel/Bridge.h for the envelope):
//
//   page -> dll  "freeze-get"  {}
//   page -> dll  "freeze-set"  { "on": bool }
//   dll -> page  "freeze"      { "on": bool, "still": bool }
//   page -> dll  "pose-list"   {}
//   dll -> page  "poses"       { "poses": [ { "event": str, "label": str } ] }
//   page -> dll  "pose-play"   { "event": str }       (empty "event" = stop)
//   dll -> page  "pose"        { "event": str, "accepted": bool, "why": str }

#pragma once

namespace Lifecast::Edit::Freeze
{
	// Registers the bridge handlers and the session callbacks. Call once, at
	// kDataLoaded, after Session::Install. Safe to call twice.
	void Install();

	// Once a frame while the editor is open. The game's input tick calls it by
	// itself; a view that holds the input, and silences that tick, calls it
	// from its own frame.
	void Frame();

	// Undoes a freeze that is on, and stops an NPC that was let loose. Safe to call at any time, from the game
	// thread; used by the game-load and new-game messages.
	void Release(const char* a_why);
}
