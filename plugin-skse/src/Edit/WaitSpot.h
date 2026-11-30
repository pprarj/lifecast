// WaitSpot.h
// Lifecast - where the second figure waits while the comparison is off, and
// the watch that keeps her there.
//
// Arithmetic only: no game header, so it is compiled as it is outside the
// game. Edit/Compare reads the numbers and moves her.

#pragma once

#include <chrono>
#include <cmath>

namespace Lifecast::Edit::WaitSpot
{
	struct Flat
	{
		double x = 0.0;
		double y = 0.0;
	};

	// How far to the side of the player she waits. Measured: standing on the
	// player she pushes the player's body, at 60 and more she does not.
	inline constexpr double kAside = 90.0;

	// With the comparison off, closer than this she is sent back.
	inline constexpr double kTooClose = 45.0;

	// Sent back at most this many times per opening, and not more often than
	// kPause: if something else moves her every frame, three returns in three
	// frames would spend the count and tell nothing.
	inline constexpr int  kReturns = 3;
	inline constexpr auto kPause = std::chrono::milliseconds(500);

	// How far above or below the spot she may be before the log says so.
	inline constexpr double kDrop = 100.0;

	// The side of an exterior cell. A reference left in the next cell is one
	// Compare refuses to bring back.
	inline constexpr double kCell = 4096.0;

	// Screen right when the character view has a frame. Without one, the right
	// of the player's own heading (radians, clockwise, 0 looks along +y).
	inline Flat Right(const Flat* a_screen, double a_heading)
	{
		if (a_screen) {
			const double length = std::hypot(a_screen->x, a_screen->y);
			if (std::isfinite(length) && length > 0.05) {
				return { a_screen->x / length, a_screen->y / length };
			}
		}
		return { std::cos(a_heading), -std::sin(a_heading) };
	}

	inline bool SameCell(const Flat& a_one, const Flat& a_other)
	{
		return std::floor(a_one.x / kCell) == std::floor(a_other.x / kCell) &&
		       std::floor(a_one.y / kCell) == std::floor(a_other.y / kCell);
	}

	// kAside to the right of the player. In an exterior, near the edge of a
	// cell, the first of right, left and the two across them that stays in the
	// player's own cell.
	inline Flat Spot(const Flat& a_player, const Flat& a_right, bool a_exterior)
	{
		const Flat sides[] = { a_right, { -a_right.x, -a_right.y }, { -a_right.y, a_right.x }, { a_right.y, -a_right.x } };
		for (const auto& side : sides) {
			const Flat spot{ a_player.x + side.x * kAside, a_player.y + side.y * kAside };
			if (!a_exterior || SameCell(a_player, spot)) {
				return spot;
			}
		}
		return { a_player.x + a_right.x * kAside, a_player.y + a_right.y * kAside };
	}

	inline double Apart(const Flat& a_one, const Flat& a_other)
	{
		return std::hypot(a_one.x - a_other.x, a_one.y - a_other.y);
	}

	enum class Act
	{
		kNothing,
		kReturn,
		kGaveUp,  // too close, and the returns of this opening are spent; once
	};

	// One per opening of the editor.
	struct Watch
	{
		using Time = std::chrono::steady_clock::time_point;

		int  returns = 0;
		bool gaveUp = false;
		bool dropSaid = false;
		bool any = false;
		Time last{};

		Act Look(double a_apart, Time a_now)
		{
			if (!(a_apart < kTooClose)) {
				return Act::kNothing;
			}
			if (any && a_now - last < kPause) {
				return Act::kNothing;
			}
			if (returns < kReturns) {
				++returns;
				any = true;
				last = a_now;
				return Act::kReturn;
			}
			if (gaveUp) {
				return Act::kNothing;
			}
			gaveUp = true;
			return Act::kGaveUp;
		}

		// True once per opening.
		bool Dropped(double a_z, double a_spotZ)
		{
			if (dropSaid || !(std::fabs(a_z - a_spotZ) > kDrop)) {
				return false;
			}
			dropSaid = true;
			return true;
		}
	};
}
