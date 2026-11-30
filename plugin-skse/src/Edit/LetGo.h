// LetGo.h
// Lifecast - what becomes of the second figure of the last opening when the
// editor opens again before she is gone.
//
// Decisions and times only: no game header, so it is compiled as it is outside
// the game. Edit/Compare reads the figure and acts.

#pragma once

#include <algorithm>
#include <chrono>

namespace Lifecast::Edit::LetGo
{
	using Time = std::chrono::steady_clock::time_point;

	// How long a body stands before the figure may be disabled.
	inline constexpr auto kSettle = std::chrono::milliseconds(1500);

	// How long a Disable stands before a delete.
	inline constexpr auto kLeave = std::chrono::milliseconds(3000);

	// How long a figure let go with no body is waited for before she is
	// disabled without one.
	inline constexpr auto kNoBody = std::chrono::milliseconds(8000);

	enum class Way
	{
		kAlready,  // Disable was called on her when the editor closed
		kNow,      // enabled, and her body has stood for kSettle: Disable now
		kLater,    // enabled, with a body still on its way: Reap disables her
	};

	// What is known of her at the moment the editor opens.
	struct Figure
	{
		bool hidden = false;  // Disable was called
		bool body = false;    // her 3D is there, loaded, and not waiting for its cull
		bool busy = false;    // something asked for another 3D and it has not come
		Time settled{};       // her body has stood for kSettle from here on
	};

	inline Way Decide(const Figure& a_figure, Time a_now)
	{
		if (a_figure.hidden) {
			return Way::kAlready;
		}
		return a_figure.body && !a_figure.busy && a_now >= a_figure.settled ? Way::kNow : Way::kLater;
	}

	// The hour her delete counts from: the Disable that was really called. A
	// figure not disabled yet has none, and Reap writes it when it disables her.
	inline Time DisabledAt(Way a_way, Time a_hiddenAt, Time a_now)
	{
		return a_way == Way::kAlready ? a_hiddenAt : a_now;
	}

	// A figure let go with Way::kLater, until Reap disables her.
	struct Body
	{
		Time        since{};         // when she was let go
		const void* root = nullptr;  // the body seen last
		Time        settled{};

		// One look: true when this body was not there at the last one.
		bool Look(const void* a_root, Time a_now)
		{
			if (!a_root || a_root == root) {
				return false;
			}
			root = a_root;
			Stir(a_now);
			return true;
		}

		// Something asked for another 3D just now.
		void Stir(Time a_now) { settled = (std::max)(settled, a_now + kSettle); }

		bool MayDisable(Time a_now) const
		{
			return root ? a_now >= settled : a_now >= (std::max)(settled, since + kNoBody);
		}
	};
}
