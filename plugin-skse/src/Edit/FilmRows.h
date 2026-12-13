// FilmRows.h
// Lifecast
//
// Which row of RaceMenu's list a slider key stands for.
//
// A row is known by its text and its callback. Two rows with the same two are
// told apart by their place among the equals: the first keeps the plain key,
// the n-th one gets "#n" after it. That number is kept beside the key and is
// never read back out of it: a mod may have a '#' in its own callback (the
// plain CBBE registers "ChangeMorphCBBE#Breasts"), and the text after that one
// is not a number.
//
// No game header here, so the rules are compiled and checked offline.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Lifecast::Edit::FilmRows
{
	struct Name
	{
		std::string k;        // the key the page gets
		int         rep = 1;  // 1 for the first row with this text and callback
	};

	// Names the rows of one read of the list, in the list's order.
	class Namer
	{
	public:
		Name Next(std::string_view a_text, std::string_view a_callback)
		{
			std::string base;
			base.reserve(a_text.size() + 1 + a_callback.size());
			base.append(a_text).append("|").append(a_callback);
			const int rep = ++_seen[base];
			if (rep == 1) {
				return { std::move(base), rep };
			}
			return { base + "#" + std::to_string(rep), rep };
		}

	private:
		std::unordered_map<std::string, int> _seen;
	};

	// The index of the a_rep-th row a_matches accepts, or -1. a_at, where the
	// last read left it, answers alone for a row with no equal before it; a
	// repeat is always counted from the top, since a_at cannot say which of the
	// equals it is now.
	template <class Matches>
	std::int64_t Find(std::uint32_t a_count, std::uint32_t a_at, int a_rep, Matches&& a_matches)
	{
		if (a_rep == 1 && a_at < a_count && a_matches(a_at)) {
			return a_at;
		}
		int seen = 0;
		for (std::uint32_t i = 0; i < a_count; ++i) {
			if (a_matches(i) && ++seen == a_rep) {
				return i;
			}
		}
		return -1;
	}
}
