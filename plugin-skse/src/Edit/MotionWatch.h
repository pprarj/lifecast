// MotionWatch.h
// Lifecast
//
// Does a character that was let loose really move (D449)? One step and then
// nothing is not moving, so the frames in which a watched bone turned are
// counted, not how far it went. A turn and not a place: far from the middle
// of the world a place is too coarse a number to see a breath in.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include <array>
#include <cmath>
#include <cstddef>

namespace Lifecast::Edit
{
	class MotionWatch
	{
	public:
		static constexpr std::size_t kBones = 3;
		using Turn = std::array<float, 3>;  // three terms of the rotation
		using Bones = std::array<Turn, kBones>;

		enum class Answer
		{
			kWatching,
			kMoves,
			kStill
		};

		static constexpr int    kFrames = 60;
		static constexpr double kSeconds = 1.5;
		static constexpr float  kStep = 0.00001f;  // from one frame to the next

		void Start() { *this = {}; }

		// One frame: how the bones are turned. The answer is given once, when
		// enough was seen.
		Answer See(const Bones& a_now, double a_seconds)
		{
			if (_answered) {
				return Answer::kWatching;
			}
			if (_have) {
				++_frames;
				_moved += Changed(a_now) ? 1 : 0;
				_seconds += a_seconds;
			}
			_last = a_now;
			_have = true;
			if (_frames < kFrames || _seconds < kSeconds) {
				return Answer::kWatching;
			}
			_answered = true;
			return _moved * 4 >= _frames ? Answer::kMoves : Answer::kStill;
		}

		int Frames() const { return _frames; }
		int Moved() const { return _moved; }

	private:
		bool Changed(const Bones& a_now) const
		{
			for (std::size_t b = 0; b < kBones; ++b) {
				for (std::size_t i = 0; i < 3; ++i) {
					if (std::abs(a_now[b][i] - _last[b][i]) > kStep) {
						return true;
					}
				}
			}
			return false;
		}

		Bones  _last{};
		bool   _have{ false };
		bool   _answered{ false };
		int    _frames{ 0 };
		int    _moved{ 0 };
		double _seconds{ 0.0 };
	};
}
