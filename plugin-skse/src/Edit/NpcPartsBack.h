// NpcPartsBack.h
// Lifecast
//
// Whether the head an NPC shows has every part her base has (D451). RaceMenu
// starts a preset from the race's own parts, takes a part only when its race
// list and its sex fit the character, and draws the head right there: a part
// it refused is in the base's list again afterwards, and not on the head. The
// values alone say nothing of it, so the pieces drawn are read: each one has
// the name of its part.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include "Edit/NpcKeep.h"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace Lifecast::Edit::NpcPartsBack
{
	namespace Keep = NpcKeep;

	// What a_want has and a_got does not, once each, in order.
	template <class T>
	std::vector<T> NotIn(const std::vector<T>& a_want, const std::vector<T>& a_got)
	{
		std::vector<T> out;
		for (const auto& w : a_want) {
			if (std::find(a_got.begin(), a_got.end(), w) == a_got.end() && std::find(out.begin(), out.end(), w) == out.end()) {
				out.push_back(w);
			}
		}
		return out;
	}

	struct Result
	{
		std::size_t              expected{ 0 };  // pieces the base's parts draw
		std::size_t              drawn{ 0 };     // pieces in the head
		std::vector<std::string> missing;        // of the expected
		std::vector<std::string> others;         // drawn and not of the base's list: the race's own

		bool Back() const { return drawn > 0 && missing.empty(); }
	};

	inline Result Compare(const std::vector<std::string>& a_expected, const Keep::Head& a_head)
	{
		const auto named = [](const std::vector<std::string>& a_list, const std::string& a_name) {
			return std::any_of(a_list.begin(), a_list.end(), [&](const std::string& a_n) { return Keep::SameName(a_n, a_name); });
		};
		Result                   out;
		std::vector<std::string> seen;
		for (const auto& name : a_expected) {
			if (named(seen, name)) {
				continue;
			}
			seen.push_back(name);
			if (!Keep::Find(a_head, name)) {
				out.missing.push_back(name);
			}
		}
		out.expected = seen.size();
		out.drawn = a_head.size();
		for (const auto& p : a_head) {
			if (!named(a_expected, p.name)) {
				out.others.push_back(p.name);
			}
		}
		return out;
	}

	// Whether every one of these pieces is in the head.
	inline bool Shows(const Keep::Head& a_head, const std::vector<std::string>& a_names)
	{
		return std::all_of(a_names.begin(), a_names.end(), [&](const std::string& a_n) { return Keep::Find(a_head, a_n) != nullptr; });
	}

	inline std::string Names(const std::vector<std::string>& a_list)
	{
		std::string out;
		for (const auto& n : a_list) {
			out += std::format("{}'{}'", out.empty() ? "" : " ", n);
		}
		return out;
	}

	inline std::string Describe(const Result& a_r)
	{
		std::string out = std::format("{} expected, {} drawn", a_r.expected, a_r.drawn);
		if (!a_r.others.empty()) {
			out += std::format(" ({} not in the base's list: {})", a_r.others.size(), Names(a_r.others));
		}
		out += a_r.Back() ? " - parts back" : " - parts MISSING";
		if (!a_r.missing.empty()) {
			out += std::format(" ({}): {}", a_r.missing.size(), Names(a_r.missing));
		}
		return out;
	}
}
