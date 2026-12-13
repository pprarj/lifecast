// Mouse.h
// Lifecast
//
// Two small decisions about the mouse under the SKSE Menu Framework view:
//
//   StagePress  whose a press is. One that begins on a window of the view or
//               on a list it opened belongs to it until every button is up,
//               wherever the cursor goes meanwhile: it never moves the camera,
//               and neither does the wheel (D448). One that begins on the
//               stage goes on over the windows.
//
//   OneCursor   the game's own arrow, drawn by the Cursor Menu's film. It
//               stands still while the window holds the input, beside the
//               cursor that moves: it is not drawn then, and it is put back as
//               it was found (D448). The menu itself stays open.
//
// Pure: no game types and no ImGui, so it is tested outside the game.

#pragma once

namespace Lifecast::Panel::Smf
{
	class StagePress
	{
	public:
		// Once a frame, before Starts and Wheel. a_over: the cursor is on a
		// window of the view or on an open list. a_pressed: some button went
		// down this frame. a_down: some button is down.
		void Frame(bool a_over, bool a_pressed, bool a_down)
		{
			_over = a_over;
			if (!a_down && !a_pressed) {
				_view = false;
			} else if (a_pressed && a_over) {
				_view = true;
			}
		}

		// A press of this frame may start a drag of the stage.
		bool Starts() const { return !_over && !_view; }
		// The wheel is the stage's.
		bool Wheel() const { return !_over && !_view; }

	private:
		bool _over{ false };
		bool _view{ false };
	};

	enum class CursorStep
	{
		kNone,
		kHidden,  // it was drawn and no longer is
		kAgain,   // something drew it again meanwhile: hidden again
		kBack,    // put back
		kGone     // nothing to put back: the film that was hidden is gone
	};

	class OneCursor
	{
	public:
		// a_film: the film now, compared by identity and nothing else; null
		// when the menu is closed. a_get() reads whether it is drawn, a_set(b)
		// writes it.
		template <class Get, class Set>
		CursorStep Step(bool a_hold, const void* a_film, Get&& a_get, Set&& a_set)
		{
			if (!a_hold) {
				const auto* film = _film;
				_film = nullptr;
				if (!film) {
					return CursorStep::kNone;
				}
				if (film != a_film) {
					return CursorStep::kGone;
				}
				a_set(true);
				return CursorStep::kBack;
			}
			if (!a_film || !a_get()) {
				return CursorStep::kNone;  // no arrow on screen, or hidden by us or by somebody else
			}
			const bool again = _film == a_film;
			a_set(false);
			_film = a_film;
			return again ? CursorStep::kAgain : CursorStep::kHidden;
		}

		// We hid it and have not put it back.
		bool Hiding() const { return _film != nullptr; }

	private:
		const void* _film{ nullptr };  // the film we hid; never dereferenced
	};
}
