// NpcCamera.h
// Lifecast - where the camera stands around the character being edited, when
// that character is not the player (D442).
//
// The camera looks level at a point of the body, the TARGET, from a distance,
// at an angle. Three numbers are kept for the player:
//
//   turn      degrees around the character; 0 is in front of the face, and a
//             positive turn shows what the same turn of the player's own body
//             shows (the face goes to the right of the screen)
//   distance  camera to target; kFace is the view the editor opens with
//   height    the target over the head: 0 is the head, negative is below it
//
// Backing away lowers the target by itself, from the head to the middle of
// the body, so the whole body ends up in the picture. A height the player
// chose is a place on the body and not an offset: getting closer keeps it, and
// backing away from it goes to the middle of the body again.
//
// At turn 0, distance kFace and height 0 the camera is where the opening puts
// it: kFace units in front of the head, at its height.
//
// No game header here, so the rules are compiled and checked offline.

#pragma once

#include <algorithm>
#include <cmath>

namespace Lifecast::Panel::NpcCamera
{
	inline constexpr double kFace = 60.0;        // the opening distance
	inline constexpr double kNearest = 33.56;    // Stage::kMinDistance
	inline constexpr double kFarthest = 320.0;   // Stage::kMaxDistance
	inline constexpr double kHeadTop = 12.0;     // the top of the head over its bone
	inline constexpr double kWholeRoom = 1.3;    // picture height over body height
	inline constexpr double kWholeLeast = 120.0; // a crouched character still gets a view of the whole
	inline constexpr double kWholeUnknown = 200.0;

	struct Vec
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
	};

	// The character, read from the game.
	struct Body
	{
		Vec    head;               // the head bone
		Vec    feet;               // the reference, on the ground
		double yaw = 0.0;          // radians, the game's angle z: 0 looks at +y, growing toward +x
		double whole = kWholeUnknown;  // the distance the whole body fits from
	};

	// What the player asked for.
	struct View
	{
		double turn = 0.0;
		double distance = kFace;
		double focus = 0.0;  // the place chosen, over the head bone
		double from = 0.0;   // how far back (Back) it was chosen; farther goes to the middle of the body
	};

	// Where the camera is, or is going.
	struct Pose
	{
		double turn = 0.0;
		double distance = kFace;
		double height = 0.0;
	};

	inline double Wrap(double a_deg)
	{
		double d = std::fmod(a_deg, 360.0);
		if (d > 180.0) {
			d -= 360.0;
		} else if (d <= -180.0) {
			d += 360.0;
		}
		return d;
	}

	// The distance from which feet to head top, with some room, fill the
	// picture. a_picture is the picture's height at a distance of one (the
	// camera frustum's top minus its bottom); zero or less when not known.
	inline double WholeDistance(const Vec& a_head, const Vec& a_feet, double a_picture)
	{
		const double tall = a_head.z + kHeadTop - a_feet.z;
		if (!(a_picture > 0.01) || !(tall > 1.0)) {
			return kWholeUnknown;
		}
		return (std::clamp)(tall * kWholeRoom / a_picture, kWholeLeast, kFarthest);
	}

	inline double HeightMin(const Body& a_b)
	{
		return (std::min)(a_b.feet.z - a_b.head.z, 0.0);
	}

	inline double HeightMax(const Body&)
	{
		return kHeadTop;
	}

	// The middle of the body over the head bone (negative).
	inline double Middle(const Body& a_b)
	{
		return (HeightMin(a_b) + HeightMax(a_b)) / 2.0;
	}

	// 0 at the face's distance or closer, 1 at the whole body's or farther.
	inline double Back(const Body& a_b, double a_distance)
	{
		const double span = a_b.whole - kFace;
		return span > 1.0 ? (std::clamp)((a_distance - kFace) / span, 0.0, 1.0) : 0.0;
	}

	inline Pose Resolve(const Body& a_b, const View& a_v)
	{
		Pose         p;
		const double back = Back(a_b, a_v.distance);
		double       h = a_v.focus;
		if (back > a_v.from && a_v.from < 1.0) {
			const double t = (back - a_v.from) / (1.0 - a_v.from);
			h += (Middle(a_b) - h) * t;
		}
		p.turn = a_v.turn;
		p.distance = a_v.distance;
		p.height = (std::clamp)(h, HeightMin(a_b), HeightMax(a_b));
		return p;
	}

	inline void Turn(View& a_v, double a_deg)
	{
		a_v.turn = Wrap(a_v.turn + a_deg);
	}

	inline void Distance(View& a_v, double a_by)
	{
		a_v.distance = (std::clamp)(a_v.distance + a_by, kNearest, kFarthest);
	}

	// From where the target is now, whatever put it there.
	inline void Height(const Body& a_b, View& a_v, double a_by)
	{
		const double now = Resolve(a_b, a_v).height;
		a_v.focus = (std::clamp)(now + a_by, HeightMin(a_b), HeightMax(a_b));
		a_v.from = Back(a_b, a_v.distance);
	}

	// The face <-> the whole body, from the one the view is nearer to. The turn
	// stays. Returns whether the view is now the whole body.
	inline bool Swap(const Body& a_b, View& a_v)
	{
		const bool whole = Back(a_b, a_v.distance) < 0.5;
		a_v.distance = whole ? a_b.whole : kFace;
		a_v.focus = 0.0;
		a_v.from = 0.0;
		return whole;
	}

	// The point looked at. It is over the head bone at the head's height and
	// over the reference at the ground, so the turn goes around the body and
	// not around a head that leans forward.
	inline Vec Target(const Body& a_b, const Pose& a_p)
	{
		const double tall = a_b.head.z - a_b.feet.z;
		const double down = tall > 1.0 ? (std::clamp)(-a_p.height / tall, 0.0, 1.0) : 0.0;
		return { a_b.head.x + (a_b.feet.x - a_b.head.x) * down, a_b.head.y + (a_b.feet.y - a_b.head.y) * down,
			a_b.head.z + a_p.height };
	}

	inline Vec Camera(const Body& a_b, const Pose& a_p)
	{
		const Vec    t = Target(a_b, a_p);
		const double a = a_b.yaw + a_p.turn * 3.14159265358979323846 / 180.0;
		return { t.x + std::sin(a) * a_p.distance, t.y + std::cos(a) * a_p.distance, t.z };
	}

	// Whether a standing figure is in the way: between the camera
	// and the target, or with the camera inside it, as seen from above, and on
	// the same floor. a_hidden widens it a little, so a camera resting on the
	// edge does not blink the figure.
	inline bool InTheWay(const Vec& a_camera, const Vec& a_target, const Vec& a_feet, const Vec& a_head, bool a_hidden)
	{
		const double lo = (std::min)(a_camera.z, a_target.z);
		const double hi = (std::max)(a_camera.z, a_target.z);
		if (a_feet.z - 20.0 > hi || a_head.z + 30.0 < lo) {
			return false;
		}
		const double dx = a_target.x - a_camera.x;
		const double dy = a_target.y - a_camera.y;
		const double reach = std::hypot(dx, dy);
		if (reach < 1.0) {
			return false;
		}
		const double x = (a_feet.x + a_head.x) / 2.0 - a_camera.x;
		const double y = (a_feet.y + a_head.y) / 2.0 - a_camera.y;
		const double along = (x * dx + y * dy) / reach;
		const double across = std::abs(x * dy - y * dx) / reach;
		const double more = a_hidden ? 8.0 : 0.0;
		return along > -15.0 - more && along < reach + 10.0 + more && across < 40.0 + more;
	}
}
