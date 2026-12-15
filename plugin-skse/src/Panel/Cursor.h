// Cursor.h
// Lifecast
//
// The page's cursor speed (D454, D455). By default the cursor on the page
// moves as the cursor of RaceMenu and of the game's other menus; the player
// may make it slower or faster in Settings ("cursorSpeed", Core/Settings.h,
// 0.25 to 3.00). Only while the Lifecast's page is on screen AND holds the
// focus: hidden by F4, closed, or with the game's own menus in front, the
// mouse of the game is left as it is.
//
// The game moves its menu cursor (MenuCursor) inside the notification of each
// mouse move event, after the first input sink (measured, 1.8.1 E1). The
// first sink is the actor panel's (Panel/ActorPanel.h); it hands every mouse
// move event here before anyone else sees it. One route per backend:
//
//   Prisma UI     route A. The page follows the game's cursor, so the raw
//                 delta of the event is multiplied by the option, with the
//                 fraction carried. At 1.00 the event is not touched.
//   Magelight UI  route B. With its page focused the game's cursor stands
//                 still and Magelight would integrate the raw delta with a
//                 scale of its own. Here the Lifecast moves the game's cursor
//                 itself - raw delta times the engine's factor times the
//                 option, held on the screen - and zeroes the event's delta.
//                 Magelight follows the game's cursor whenever it moves, and
//                 with the delta zeroed nothing else adds to it: the factor
//                 cannot double, whatever a later Magelight or the game does.
//   others        nothing (the SKSE Menu Framework's window follows the
//                 system cursor; Meridian UI has no package).
//
// THE ENGINE'S FACTOR (route B) is not a fixed number: it is learned from the
// game's own cursor while the page is not focused - the move seen at one
// event over the raw delta of the event before (Panel/CursorSpeed.h,
// Learner). Two sources: with RaceMenu open, and in any other moment the
// cursor moves (the main menu, the inventory). Before either has enough
// pairs, the MenuCursor's own defaultMouseSpeed times cursorSensitivity.
//
// Log, "[cursor]": one line when the page takes the focus (backend, route,
// option, engine factor and its source, the sink's index); one when a span
// ends (the focus lost, or the option changed) with what moved for how much
// raw input; one when the option changes; one the first time a source of the
// engine's factor is ready. Never one per event.

#pragma once

namespace RE
{
	class MouseMoveEvent;
}

namespace Lifecast::Panel::Cursor
{
	// From the first input sink, inside the input notification, on the game
	// thread: one mouse move event, before any other sink sees it. a_sinkIndex
	// is where that sink stands now (read only when the focus is taken).
	void OnMouseMove(RE::MouseMoveEvent* a_event, int (*a_sinkIndex)());

	// The "cursorSpeed" setting changed (Core/Settings.cpp). Game thread.
	void SpeedChanged(double a_from, double a_to);
}
