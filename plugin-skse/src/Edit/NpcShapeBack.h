// NpcShapeBack.h
// Lifecast
//
// Whether the shape of an NPC's face came back with the preset (D447). RaceMenu
// keeps a preset's sculpt by the path of each part's morph file, and may take a
// preset, return true, and draw the head without it; nothing it returns says
// so. So the head is read: once built from the preset without its sculpt, once
// with it. What moved between the two, vertex by vertex, is compared with what
// the preset says has to move.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include "Edit/NpcBodyData.h"
#include "Edit/NpcKeep.h"

#include <format>

namespace Lifecast::Edit::NpcShapeBack
{
	namespace Keep = NpcKeep;

	// ---- the texts --------------------------------------------------------------

	// The preset without the sculpt: the same parts, sliders, values and body.
	// Empty when it does not read.
	inline std::string Plain(std::string a_text)
	{
		auto shape = NpcBodyData::ShapeOf(a_text);
		shape.sculpt.reset();
		shape.divisor.reset();
		return NpcBodyData::SetShape(a_text, shape) ? a_text : std::string();
	}

	// The same without the body too. A preset's sculpt and body are what
	// RaceMenu files texts of in its own table; this one has none of them.
	inline std::string Bare(std::string a_text)
	{
		auto out = Plain(std::move(a_text));
		for (const auto* name : NpcBodyData::kSections) {
			if (!out.empty() && !NpcBodyData::DropRootMember(out, name)) {
				return {};
			}
		}
		return out;
	}

	// ---- what the preset says -----------------------------------------------------

	struct Move
	{
		std::uint32_t index{ 0 };
		Keep::Vec3    by;
	};

	struct Host
	{
		std::string       path;  // PlainPath
		std::vector<Move> moves;
	};

	inline std::vector<Host> HostsOf(std::string_view a_text)
	{
		std::vector<Host> out;
		const auto        shape = NpcBodyData::ShapeOf(a_text);
		if (!shape.sculpt) {
			return out;
		}
		const auto list = NpcBodyData::Parse(*shape.sculpt);
		if (!list.is_array()) {
			return out;
		}
		double divisor = 1.0;
		if (shape.divisor) {
			const auto d = NpcBodyData::Parse(*shape.divisor);
			if (d.is_number() && d.get<double>() > 0.0) {
				divisor = d.get<double>();
			}
		}
		for (const auto& h : list) {
			Host host;
			host.path = Keep::PlainPath(NpcBodyData::detail::Str(h, "host"));
			for (const auto& m : NpcBodyData::detail::List(h, "data")) {
				if (!m.is_array() || m.size() < 4) {
					continue;
				}
				const auto at = [&](std::size_t a_i) { return static_cast<float>(NpcBodyData::detail::Number(m[a_i]) / divisor); };
				Move       move;
				move.index = static_cast<std::uint32_t>(NpcBodyData::detail::Number(m[0]));
				move.by = { at(1), at(2), at(3) };
				if (Keep::Length(move.by) > 0.0) {
					host.moves.push_back(move);
				}
			}
			if (!host.path.empty() && !host.moves.empty()) {
				out.push_back(std::move(host));
			}
		}
		return out;
	}

	// ---- what the head shows ----------------------------------------------------------

	// The piece of the head each morph file is for: name and path.
	using PieceHosts = std::vector<std::pair<std::string, std::string>>;

	struct PieceShape
	{
		std::string name;
		double      expected{ 0.0 };  // the mean move the preset asks for, over all the piece's vertices
		double      found{ 0.0 };     // the mean move between the two heads
		double      error{ 0.0 };     // the mean distance between the two
		bool        back{ false };
	};

	struct Result
	{
		std::vector<PieceShape> pieces;
		int                     unread{ 0 };  // sculpted files with no piece to compare

		bool Measured() const { return !pieces.empty(); }
		bool Back() const
		{
			return Measured() && std::all_of(pieces.begin(), pieces.end(), [](const PieceShape& a_p) { return a_p.back; });
		}
	};

	// A shape that did not come leaves an error as large as the shape itself.
	inline constexpr double kErrorShare = 0.25;
	inline constexpr double kErrorFloor = 0.0005;

	inline Result Measure(const std::vector<Host>& a_hosts, const PieceHosts& a_worn, const Keep::Head& a_plain, const Keep::Head& a_now)
	{
		Result out;
		for (const auto& h : a_hosts) {
			bool any = false;
			for (const auto& [name, path] : a_worn) {
				if (Keep::PlainPath(path) != h.path) {
					continue;
				}
				const auto* plain = Keep::Find(a_plain, name);
				const auto* now = Keep::Find(a_now, name);
				if (!plain || !now || plain->shape.empty() || plain->shape.size() != now->shape.size()) {
					continue;
				}
				std::vector<Keep::Vec3> want(plain->shape.size());
				for (const auto& m : h.moves) {
					if (m.index < want.size()) {
						want[m.index] = m.by;
					}
				}
				PieceShape p;
				p.name = name;
				for (std::size_t i = 0; i < want.size(); ++i) {
					const auto moved = Keep::Sub(now->shape[i], plain->shape[i]);
					p.expected += Keep::Length(want[i]);
					p.found += Keep::Length(moved);
					p.error += Keep::Length(Keep::Sub(moved, want[i]));
				}
				const auto n = static_cast<double>(want.size());
				p.expected /= n;
				p.found /= n;
				p.error /= n;
				p.back = p.error <= (std::max)(kErrorFloor, p.expected * kErrorShare);
				out.pieces.push_back(std::move(p));
				any = true;
			}
			out.unread += any ? 0 : 1;
		}
		return out;
	}

	inline std::string Describe(const Result& a_r)
	{
		std::string out;
		for (const auto& p : a_r.pieces) {
			out += std::format("{}'{}' expected {:.4f} found {:.4f}{}", out.empty() ? "" : ", ", p.name, p.expected, p.found, p.back ? "" : " (NOT it)");
		}
		if (a_r.unread) {
			out += std::format("{}{} sculpted morph file(s) with no piece of this head to compare", out.empty() ? "" : "; ", a_r.unread);
		}
		return out.empty() ? "nothing to compare" : out;
	}
}
