// CursorSpeed.h
// Lifecast
//
// The pure part of the page's cursor speed (D454, D455): the option's range,
// the scaling of a raw mouse delta with the fraction kept, the engine's own
// cursor factor learned from what the engine does, and the step that moves a
// cursor and holds it on the screen. No game type here: Panel/Cursor.cpp
// reads the game and calls these, and Dev tests call them offline.
//
// D455: by default the page's cursor moves as the game's menus move theirs;
// slower or faster only by the player's choice, the "cursorSpeed" setting.

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace Lifecast::Panel::CursorSpeed
{
	inline constexpr double kMin = 0.25;
	inline constexpr double kMax = 3.0;
	inline constexpr double kStep = 0.05;
	inline constexpr double kDefault = 1.0;

	// A value the setting accepts: inside the range and on the step (a JSON
	// number from the page may carry a binary tail, 0.30000000000000004).
	inline bool Valid(double a_value)
	{
		if (!std::isfinite(a_value) || a_value < kMin - 1e-9 || a_value > kMax + 1e-9) {
			return false;
		}
		const double steps = a_value / kStep;
		return std::fabs(steps - std::round(steps)) < 1e-6;
	}

	// One axis of a raw delta times a_factor, truncated toward zero, with the
	// fraction carried to the next event - without the carry a delta of 1 at
	// 0.5 would be 0 every time (the 1.8.1 E1 probe's rule).
	inline std::int32_t Scale(std::int32_t a_raw, double a_factor, double& a_carry)
	{
		const double want = static_cast<double>(a_raw) * a_factor + a_carry;
		const double out = std::trunc(want);
		a_carry = want - out;
		return static_cast<std::int32_t>(out);
	}

	// A cursor coordinate moved by a_delta and held in [0, a_extent], the
	// range the game's own cursor reaches (1.8.1 E1: 0 to 2560 and 0 to 1440
	// on a 2560x1440 screen). a_extent <= 0: no bound known, only >= 0.
	inline float Step(float a_pos, double a_delta, float a_extent)
	{
		double out = static_cast<double>(a_pos) + a_delta;
		if (out < 0.0) {
			out = 0.0;
		}
		if (a_extent > 0.0f && out > static_cast<double>(a_extent)) {
			out = static_cast<double>(a_extent);
		}
		return static_cast<float>(out);
	}

	// Engine pixels per raw mouse count, learned from pairs of events: the
	// cursor's move seen at one event over the raw delta of the event before
	// (the engine moves the cursor inside the notification of that event,
	// after the first sink - measured, 1.8.1 E1). A pair counts only when it
	// looks like a free move: both points away from the edge, both deltas
	// non-zero, events close in time, a ratio in a sane band.
	class Learner
	{
	public:
		static constexpr int    kReady = 30;
		static constexpr int    kDecayAt = 400;
		static constexpr double kRatioLo = 0.05;
		static constexpr double kRatioHi = 20.0;

		// a_moved*: the cursor's move; a_raw*: the raw delta it answers.
		// Returns true when the pair was taken.
		bool Add(double a_movedX, double a_movedY, std::int32_t a_rawX, std::int32_t a_rawY)
		{
			const double moved = std::fabs(a_movedX) + std::fabs(a_movedY);
			const double raw = static_cast<double>(std::abs(a_rawX)) + static_cast<double>(std::abs(a_rawY));
			if (raw <= 0.0 || moved <= 0.0) {
				return false;
			}
			const double r = moved / raw;
			if (r < kRatioLo || r > kRatioHi) {
				return false;
			}
			sumMoved_ += moved;
			sumRaw_ += raw;
			++pairs_;
			++total_;
			if (pairs_ >= kDecayAt) {
				sumMoved_ *= 0.5;
				sumRaw_ *= 0.5;
				pairs_ /= 2;
			}
			return true;
		}

		bool   Ready() const { return total_ >= kReady && sumRaw_ > 0.0; }
		double Value() const { return sumRaw_ > 0.0 ? sumMoved_ / sumRaw_ : 0.0; }
		int    Pairs() const { return total_; }

	private:
		double sumMoved_ = 0.0;
		double sumRaw_ = 0.0;
		int    pairs_ = 0;  // in the sums now (halved with them)
		int    total_ = 0;  // ever taken
	};
}
