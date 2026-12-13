// NpcSaveData.h
// Lifecast
//
// What the save keeps of an NPC edited and finished (E29): the base's values
// at the save, the RaceMenu preset the head is built from (its sculpt keeps
// the package's shape), the textures each piece of the head is painted with,
// and the morph files lent to a part. Written to the SKSE co-save as one
// record, read back after every load; nothing goes into the game's own save.
//
// Pure: no game types, so it is tested outside the game. Form ids are plain
// numbers here; the caller resolves them through the co-save.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Lifecast::Edit::NpcSaveData
{
	inline constexpr std::uint32_t kVersion = 1;
	inline constexpr std::size_t   kMorphs = 19;
	inline constexpr std::size_t   kParts = 4;
	inline constexpr std::size_t   kSlots = 8;  // NpcKeep::kSlots

	// Sanity bounds of a record read back: anything past them is not ours.
	inline constexpr std::uint32_t kMaxNpcs = 4096;
	inline constexpr std::uint32_t kMaxText = 64u * 1024u * 1024u;
	inline constexpr std::uint32_t kMaxList = 4096;

	struct Paint
	{
		std::string                       piece;     // the shape's name in the head
		std::array<std::string, kSlots>   textures;  // as the head reads them; slot 6 empty: the rebuild's tint
	};

	struct Lend
	{
		std::uint32_t part{ 0 };
		std::uint32_t index{ 0 };  // the morph file's place in the part
		std::string   path;
	};

	struct Npc
	{
		std::uint32_t                    base{ 0 };
		std::uint32_t                    ref{ 0 };  // the character the preset is loaded on
		bool                             generic{ false };
		// The base's values (NpcSnapshot).
		bool                             hasFace{ false };
		std::array<float, kMorphs>       morphs{};
		std::array<std::int32_t, kParts> parts{};
		std::vector<std::uint32_t>       heads;
		float                            weight{ 0.0f };
		float                            height{ 0.0f };
		bool                             hasHrd{ false };
		std::uint32_t                    hairColor{ 0 };  // a form of a plugin, or 0
		bool                             ownHair{ false };  // a free colour: the form is made again with hairRgb
		std::uint32_t                    hairRgb{ 0 };
		std::uint32_t                    faceDetails{ 0 };  // the complexion, never the set made in memory
		std::uint32_t                    bodyTint{ 0 };     // RGBA
		std::string                      preset;            // the .jslot text
		std::vector<Paint>               paint;
		std::vector<Lend>                lends;
	};

	// ---- writing -----------------------------------------------------------------

	class Writer
	{
	public:
		void U8(std::uint8_t a_v) { _out.push_back(static_cast<char>(a_v)); }
		void U32(std::uint32_t a_v)
		{
			for (int i = 0; i < 4; ++i) {
				_out.push_back(static_cast<char>((a_v >> (8 * i)) & 0xFF));
			}
		}
		void I32(std::int32_t a_v) { U32(static_cast<std::uint32_t>(a_v)); }
		void F32(float a_v)
		{
			std::uint32_t u = 0;
			std::memcpy(&u, &a_v, sizeof(u));
			U32(u);
		}
		void Text(std::string_view a_s)
		{
			U32(static_cast<std::uint32_t>(a_s.size()));
			_out.append(a_s.data(), a_s.size());
		}
		std::string& Out() { return _out; }

	private:
		std::string _out;
	};

	class Reader
	{
	public:
		explicit Reader(std::string_view a_in) :
			_in(a_in) {}

		bool U8(std::uint8_t& a_v)
		{
			if (_at + 1 > _in.size()) {
				return Fail();
			}
			a_v = static_cast<std::uint8_t>(_in[_at++]);
			return true;
		}
		bool U32(std::uint32_t& a_v)
		{
			if (_at + 4 > _in.size()) {
				return Fail();
			}
			a_v = 0;
			for (int i = 0; i < 4; ++i) {
				a_v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(_in[_at++])) << (8 * i);
			}
			return true;
		}
		bool I32(std::int32_t& a_v)
		{
			std::uint32_t u = 0;
			if (!U32(u)) {
				return false;
			}
			a_v = static_cast<std::int32_t>(u);
			return true;
		}
		bool F32(float& a_v)
		{
			std::uint32_t u = 0;
			if (!U32(u)) {
				return false;
			}
			std::memcpy(&a_v, &u, sizeof(u));
			return true;
		}
		bool Bool(bool& a_v)
		{
			std::uint8_t b = 0;
			if (!U8(b) || b > 1) {
				return Fail();
			}
			a_v = b == 1;
			return true;
		}
		bool Text(std::string& a_s)
		{
			std::uint32_t n = 0;
			if (!U32(n) || n > kMaxText || _at + n > _in.size()) {
				return Fail();
			}
			a_s.assign(_in.data() + _at, n);
			_at += n;
			return true;
		}
		bool Count(std::uint32_t& a_n, std::uint32_t a_max) { return U32(a_n) && (a_n <= a_max || Fail()); }
		bool Done() const { return _ok && _at == _in.size(); }
		bool Ok() const { return _ok; }

	private:
		bool Fail()
		{
			_ok = false;
			return false;
		}

		std::string_view _in;
		std::size_t      _at{ 0 };
		bool             _ok{ true };
	};

	inline std::string Encode(const std::vector<Npc>& a_list)
	{
		Writer w;
		w.U32(static_cast<std::uint32_t>(a_list.size()));
		for (const auto& n : a_list) {
			w.U32(n.base);
			w.U32(n.ref);
			w.U8(n.generic ? 1 : 0);
			w.U8(n.hasFace ? 1 : 0);
			for (const float m : n.morphs) {
				w.F32(m);
			}
			for (const auto p : n.parts) {
				w.I32(p);
			}
			w.U32(static_cast<std::uint32_t>(n.heads.size()));
			for (const auto h : n.heads) {
				w.U32(h);
			}
			w.F32(n.weight);
			w.F32(n.height);
			w.U8(n.hasHrd ? 1 : 0);
			w.U32(n.hairColor);
			w.U8(n.ownHair ? 1 : 0);
			w.U32(n.hairRgb);
			w.U32(n.faceDetails);
			w.U32(n.bodyTint);
			w.Text(n.preset);
			w.U32(static_cast<std::uint32_t>(n.paint.size()));
			for (const auto& p : n.paint) {
				w.Text(p.piece);
				for (const auto& t : p.textures) {
					w.Text(t);
				}
			}
			w.U32(static_cast<std::uint32_t>(n.lends.size()));
			for (const auto& l : n.lends) {
				w.U32(l.part);
				w.U32(l.index);
				w.Text(l.path);
			}
		}
		return std::move(w.Out());
	}

	// False, and a_out empty, when the bytes are not a whole record of this
	// version: a part of one is never taken.
	inline bool Decode(std::string_view a_in, std::vector<Npc>& a_out)
	{
		a_out.clear();
		Reader        r(a_in);
		std::uint32_t count = 0;
		if (!r.Count(count, kMaxNpcs)) {
			return false;
		}
		std::vector<Npc> list;
		for (std::uint32_t i = 0; i < count; ++i) {
			Npc n;
			bool ok = r.U32(n.base) && r.U32(n.ref) && r.Bool(n.generic) && r.Bool(n.hasFace);
			for (auto& m : n.morphs) {
				ok = ok && r.F32(m);
			}
			for (auto& p : n.parts) {
				ok = ok && r.I32(p);
			}
			std::uint32_t heads = 0;
			ok = ok && r.Count(heads, kMaxList);
			for (std::uint32_t h = 0; ok && h < heads; ++h) {
				std::uint32_t id = 0;
				ok = r.U32(id);
				n.heads.push_back(id);
			}
			ok = ok && r.F32(n.weight) && r.F32(n.height) && r.Bool(n.hasHrd) && r.U32(n.hairColor) && r.Bool(n.ownHair) &&
			     r.U32(n.hairRgb) && r.U32(n.faceDetails) && r.U32(n.bodyTint) && r.Text(n.preset);
			std::uint32_t paints = 0;
			ok = ok && r.Count(paints, kMaxList);
			for (std::uint32_t p = 0; ok && p < paints; ++p) {
				Paint one;
				ok = r.Text(one.piece);
				for (auto& t : one.textures) {
					ok = ok && r.Text(t);
				}
				n.paint.push_back(std::move(one));
			}
			std::uint32_t lends = 0;
			ok = ok && r.Count(lends, kMaxList);
			for (std::uint32_t l = 0; ok && l < lends; ++l) {
				Lend one;
				ok = r.U32(one.part) && r.U32(one.index) && r.Text(one.path);
				n.lends.push_back(std::move(one));
			}
			if (!ok) {
				return false;
			}
			list.push_back(std::move(n));
		}
		if (!r.Done()) {
			return false;
		}
		a_out = std::move(list);
		return true;
	}

	// ---- what a load does with each base ----------------------------------------

	enum class Step
	{
		kRestore,   // the loaded save has it: the preset and the values go on again
		kRollBack,  // edited in this run of the game, and the loaded save does not have it: back to the package
		kNothing,
	};

	// a_touched: the base was edited, or put back from a save, since the game
	// started. a_saved: the save just loaded has it.
	inline Step StepFor(bool a_touched, bool a_saved)
	{
		return a_saved ? Step::kRestore : a_touched ? Step::kRollBack : Step::kNothing;
	}

	// The textures a piece is painted with, by its name in the head (the
	// first entry of that name); null when it has none.
	inline const Paint* PaintFor(const std::vector<Paint>& a_plan, std::string_view a_piece)
	{
		for (const auto& p : a_plan) {
			if (p.piece.size() == a_piece.size()) {
				bool same = true;
				for (std::size_t i = 0; same && i < a_piece.size(); ++i) {
					const auto lo = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
					same = lo(p.piece[i]) == lo(a_piece[i]);
				}
				if (same) {
					return &p;
				}
			}
		}
		return nullptr;
	}
}
