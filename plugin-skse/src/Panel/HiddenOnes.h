// HiddenOnes.h
// Lifecast
//
// Who is hidden because they stand between the camera and the character being
// edited (D445), and when each is given back. A body is hidden by its 3D root,
// and the root is kept with it: one whose 3D was made again has another root,
// which nobody hid, and is looked at afresh.
//
// Pure: no game types, so it is tested outside the game. Root is any handle
// that keeps what it points to alive and compares by identity.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace Lifecast::Panel
{
	enum class Hiding
	{
		kHidden,   // stands in the way: hidden now
		kShown,    // out of the way: given back
		kRebuilt,  // its 3D was made again: the old one is let go of, the new one was never hidden
		kGone      // not among the bodies near any more: given back
	};

	template <class Root>
	class HiddenOnes
	{
	public:
		struct Body
		{
			std::uint32_t id{ 0 };
			Root          root{};
		};

		struct Change
		{
			std::uint32_t id{ 0 };
			Hiding        what{ Hiding::kHidden };
		};

		struct Given
		{
			std::size_t given{ 0 };
			std::size_t left{ 0 };  // still hidden when read back
		};

		bool Has(std::uint32_t a_id) const
		{
			return std::any_of(_hidden.begin(), _hidden.end(), [a_id](const Body& a_b) { return a_b.id == a_id; });
		}
		std::size_t Count() const { return _hidden.size(); }

		// One look at the bodies near. a_inWay(body, hidden now) says who stands
		// in the way; a_get(root) and a_set(root, hide) read and write the mark.
		// A body something else has hidden already is left alone.
		template <class InWay, class Get, class Set>
		std::vector<Change> Look(const std::vector<Body>& a_near, InWay a_inWay, Get a_get, Set a_set)
		{
			std::vector<Change> out;
			std::erase_if(_hidden, [&](const Body& a_b) {
				const auto it = std::find_if(a_near.begin(), a_near.end(), [&](const Body& a_n) { return a_n.id == a_b.id; });
				if (it != a_near.end() && it->root == a_b.root) {
					return false;
				}
				a_set(a_b.root, false);
				out.push_back({ a_b.id, it == a_near.end() ? Hiding::kGone : Hiding::kRebuilt });
				return true;
			});
			for (const auto& b : a_near) {
				const bool hidden = Has(b.id);
				const bool inWay = a_inWay(b, hidden);
				if (inWay && hidden) {
					if (!a_get(b.root)) {
						a_set(b.root, true);  // the game drew it again
					}
				} else if (inWay) {
					if (!a_get(b.root)) {
						a_set(b.root, true);
						_hidden.push_back(b);
						out.push_back({ b.id, Hiding::kHidden });
					}
				} else if (hidden) {
					a_set(b.root, false);
					std::erase_if(_hidden, [&](const Body& a_b) { return a_b.id == b.id; });
					out.push_back({ b.id, Hiding::kShown });
				}
			}
			return out;
		}

		template <class Get, class Set>
		Given GiveBack(Get a_get, Set a_set)
		{
			Given out;
			out.given = _hidden.size();
			for (const auto& b : _hidden) {
				a_set(b.root, false);
				out.left += a_get(b.root) ? 1 : 0;
			}
			_hidden.clear();
			return out;
		}

	private:
		std::vector<Body> _hidden;
	};
}
