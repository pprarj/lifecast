// NpcKeep.h
// Lifecast
//
// The arithmetic and the preset text behind D392: editing one thing on an NPC
// changes only that thing. RaceMenu builds an edited NPC's head from its parts
// and no longer uses the finished head the game (or an appearance mod) ships,
// so what exists only in the finished head - its shape and its textures - has
// to be carried over. The shape goes as a per-vertex difference, finished
// minus rebuilt, in the preset's own "morphs.sculpt".
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lifecast::Edit::NpcKeep
{
	struct Vec3
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
	};

	inline float Length(const Vec3& a_v) { return std::sqrt(a_v.x * a_v.x + a_v.y * a_v.y + a_v.z * a_v.z); }
	inline Vec3  Sub(const Vec3& a_a, const Vec3& a_b) { return { a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z }; }

	// p' = r * (p * s) + t, rows first, as the game's NiTransform.
	struct Xform
	{
		float r[3][3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		Vec3  t;
		float s{ 1.0f };

		Vec3 Apply(const Vec3& a_p) const
		{
			const Vec3 q{ a_p.x * s, a_p.y * s, a_p.z * s };
			return { r[0][0] * q.x + r[0][1] * q.y + r[0][2] * q.z + t.x, r[1][0] * q.x + r[1][1] * q.y + r[1][2] * q.z + t.y,
				r[2][0] * q.x + r[2][1] * q.y + r[2][2] * q.z + t.z };
		}

		// The rotation is orthonormal, so its inverse is its transpose.
		Vec3 ApplyInverse(const Vec3& a_p) const
		{
			const Vec3  q = Sub(a_p, t);
			const float k = s != 0.0f ? 1.0f / s : 1.0f;
			return { (r[0][0] * q.x + r[1][0] * q.y + r[2][0] * q.z) * k, (r[0][1] * q.x + r[1][1] * q.y + r[2][1] * q.z) * k,
				(r[0][2] * q.x + r[1][2] * q.y + r[2][2] * q.z) * k };
		}
	};

	struct Bone
	{
		std::string name;
		Xform       skinToBone;
	};

	inline constexpr std::size_t      kSlots = 8;
	inline constexpr std::size_t      kTintSlot = 6;  // the face tint: RaceMenu sets it on its own
	inline constexpr std::string_view kHeadBone = "NPC Head [Head]";

	// One geometry of a head, as read.
	struct Piece
	{
		std::string                     name;
		std::uintptr_t                  geometry{ 0 };
		std::uint32_t                   vertices{ 0 };
		bool                            fod{ false };
		std::vector<Vec3>               shape;  // the morphed base (FOD), in the piece's own space
		std::vector<Bone>               bones;
		bool                            hasTextures{ false };
		std::array<std::string, kSlots> textures;
		bool                            hasHairTint{ false };
		Vec3                            hairTint;
	};

	using Head = std::vector<Piece>;

	// The game compares names whatever their case.
	inline bool SameName(std::string_view a_a, std::string_view a_b)
	{
		return std::equal(a_a.begin(), a_a.end(), a_b.begin(), a_b.end(), [](char a_x, char a_y) {
			return std::tolower(static_cast<unsigned char>(a_x)) == std::tolower(static_cast<unsigned char>(a_y));
		});
	}

	inline const Piece* Find(const Head& a_head, std::string_view a_name)
	{
		for (const auto& p : a_head) {
			if (SameName(p.name, a_name)) {
				return &p;
			}
		}
		return nullptr;
	}

	inline const Bone* FindBone(const Piece& a_piece, std::string_view a_name)
	{
		for (const auto& b : a_piece.bones) {
			if (b.name == a_name) {
				return &b;
			}
		}
		return nullptr;
	}

	// ---- the shape ---------------------------------------------------------

	// The finished head's vertices moved into the rebuilt piece's space. The
	// two meshes may sit at different heights and be bound to the skeleton
	// with different offsets; both bindings of one bone lead to the same spot
	// of that bone. The head bone is used, else the first one both have.
	// a_spread is how far apart another shared bone would put a vertex: 0 when
	// every bone agrees. Empty when no bone is shared.
	inline std::vector<Vec3> ToSpaceOf(const Piece& a_from, const Piece& a_to, float& a_spread)
	{
		a_spread = 0.0f;
		const Bone* from = FindBone(a_from, kHeadBone);
		const Bone* to = from ? FindBone(a_to, kHeadBone) : nullptr;
		if (!from || !to) {
			from = to = nullptr;
			for (const auto& b : a_from.bones) {
				if (const auto* o = FindBone(a_to, b.name)) {
					from = &b;
					to = o;
					break;
				}
			}
		}
		std::vector<Vec3> out;
		if (!from || !to) {
			return out;
		}
		out.reserve(a_from.shape.size());
		for (const auto& p : a_from.shape) {
			out.push_back(to->skinToBone.ApplyInverse(from->skinToBone.Apply(p)));
		}
		const std::size_t step = (std::max)(std::size_t{ 1 }, a_from.shape.size() / 16);
		for (const auto& b : a_from.bones) {
			const auto* o = &b == from ? nullptr : FindBone(a_to, b.name);
			if (!o) {
				continue;
			}
			for (std::size_t i = 0; i < a_from.shape.size(); i += step) {
				const Vec3 q = o->skinToBone.ApplyInverse(b.skinToBone.Apply(a_from.shape[i]));
				a_spread = (std::max)(a_spread, Length(Sub(q, out[i])));
			}
		}
		return out;
	}

	struct Distance
	{
		bool   ok{ false };
		double mean{ 0.0 };
		double max{ 0.0 };
	};

	inline Distance Compare(const std::vector<Vec3>& a_a, const std::vector<Vec3>& a_b)
	{
		Distance d;
		if (a_a.empty() || a_a.size() != a_b.size()) {
			return d;
		}
		d.ok = true;
		double sum = 0.0;
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			const double l = Length(Sub(a_a[i], a_b[i]));
			sum += l;
			d.max = (std::max)(d.max, l);
		}
		d.mean = sum / static_cast<double>(a_a.size());
		return d;
	}

	// The preset stores a vertex offset as whole numbers over this divisor.
	inline constexpr int kDivisor = 10000;

	// The shape a part swapped in should take (D392). The part it replaced
	// was moved, vertex by vertex, from a_oldRebuilt to a_oldWanted; each
	// vertex of the new part moves as the nearest vertex of the old one did.
	// Both rebuilt pieces are read in the same space. Empty when a vertex of
	// the new part is farther than a_reach from every old vertex: then the two
	// are not in the same place, and nothing is carried. a_far is the largest
	// nearest distance found.
	inline std::vector<Vec3> CarryOver(const std::vector<Vec3>& a_oldRebuilt, const std::vector<Vec3>& a_oldWanted,
		const std::vector<Vec3>& a_new, float a_reach, float& a_far)
	{
		a_far = 0.0f;
		if (a_oldRebuilt.empty() || a_oldRebuilt.size() != a_oldWanted.size() || a_new.empty()) {
			return {};
		}
		std::vector<Vec3> out;
		out.reserve(a_new.size());
		for (const auto& v : a_new) {
			std::size_t best = 0;
			float       bestD = (std::numeric_limits<float>::max)();
			for (std::size_t j = 0; j < a_oldRebuilt.size(); ++j) {
				const float d = Length(Sub(v, a_oldRebuilt[j]));
				if (d < bestD) {
					bestD = d;
					best = j;
				}
			}
			a_far = (std::max)(a_far, bestD);
			if (!(bestD <= a_reach)) {
				return {};
			}
			const Vec3 move = Sub(a_oldWanted[best], a_oldRebuilt[best]);
			out.push_back({ v.x + move.x, v.y + move.y, v.z + move.z });
		}
		return out;
	}

	struct Offset
	{
		std::uint16_t index{ 0 };
		int           x{ 0 }, y{ 0 }, z{ 0 };
	};

	// a_wanted - a_now, one entry per vertex that moves.
	inline std::vector<Offset> Offsets(const std::vector<Vec3>& a_wanted, const std::vector<Vec3>& a_now)
	{
		std::vector<Offset> out;
		if (a_wanted.size() != a_now.size() || a_wanted.size() > 0x10000) {
			return out;
		}
		const auto whole = [](float a_v) {
			return static_cast<int>(std::lround(std::clamp(static_cast<double>(a_v) * kDivisor, -2.0e9, 2.0e9)));
		};
		for (std::size_t i = 0; i < a_wanted.size(); ++i) {
			const Vec3 d = Sub(a_wanted[i], a_now[i]);
			if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.z)) {
				continue;
			}
			const Offset o{ static_cast<std::uint16_t>(i), whole(d.x), whole(d.y), whole(d.z) };
			if (o.x || o.y || o.z) {
				out.push_back(o);
			}
		}
		return out;
	}

	// Why a piece cannot get its shape back; empty when it can.
	inline std::string WhyNot(const Piece& a_live, const Piece* a_rebuilt)
	{
		if (!a_rebuilt) {
			return "not in the rebuilt head";
		}
		if (a_live.vertices != a_rebuilt->vertices) {
			return "vertex counts differ (" + std::to_string(a_live.vertices) + " finished, " + std::to_string(a_rebuilt->vertices) +
			       " rebuilt)";
		}
		if (!a_live.fod) {
			return "no FOD in the finished head";
		}
		if (!a_rebuilt->fod) {
			return "no FOD in the rebuilt head";
		}
		if (a_live.shape.size() != a_rebuilt->shape.size()) {
			return "FOD lengths differ (" + std::to_string(a_live.shape.size()) + " finished, " +
			       std::to_string(a_rebuilt->shape.size()) + " rebuilt)";
		}
		if (a_live.shape.size() > 0x10000) {
			return "more vertices than the preset can index";
		}
		return {};
	}

	// ---- paths -------------------------------------------------------------

	// Lower case, backslashes, without the leading "data\" and "textures\":
	// the forms a path takes in a mesh, a texture set and a record.
	inline std::string PlainPath(std::string_view a_path)
	{
		std::string p;
		p.reserve(a_path.size());
		for (const char c : a_path) {
			p.push_back(c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
		}
		std::size_t at = 0;
		while (at < p.size() && p[at] == '\\') {
			++at;
		}
		for (const std::string_view lead : { std::string_view("data\\"), std::string_view("textures\\") }) {
			if (std::string_view(p).substr(at).starts_with(lead)) {
				at += lead.size();
			}
		}
		return p.substr(at);
	}

	inline std::string StemOf(std::string_view a_path)
	{
		std::string p = PlainPath(a_path);
		if (const auto slash = p.find_last_of('\\'); slash != std::string::npos) {
			p.erase(0, slash + 1);
		}
		if (const auto dot = p.find_last_of('.'); dot != std::string::npos) {
			p.resize(dot);
		}
		return p;
	}

	// The slots, but the face tint's, where the two differ.
	inline std::vector<int> TexturesThatDiffer(const Piece& a_a, const Piece& a_b)
	{
		std::vector<int> out;
		for (std::size_t i = 0; i < kSlots; ++i) {
			if (i != kTintSlot && PlainPath(a_a.textures[i]) != PlainPath(a_b.textures[i])) {
				out.push_back(static_cast<int>(i));
			}
		}
		return out;
	}

	// ---- the complexion chosen over an NPC (D403) ----------------------------

	// The slots the body shares with the face: diffuse, normal, subsurface and
	// specular. A face that takes one of them from another skin than the
	// body's shows a seam at the neck.
	inline constexpr std::array<std::size_t, 4> kSkinSlots = { 0, 1, 2, 7 };

	inline bool IsSkinSlot(std::size_t a_slot)
	{
		return std::find(kSkinSlots.begin(), kSkinSlots.end(), a_slot) != kSkinSlots.end();
	}

	struct ComplexionSlots
	{
		std::vector<int> taken;    // the complexion's own: painted over the package's skin
		std::vector<int> refused;  // the complexion's own too, but a skin slot: left to the package
	};

	// What a complexion is: the slots where its texture set names a texture
	// the race's default face set does not (every game complexion differs
	// there only in the detail map). Of those, a skin slot stays the
	// package's, so the face keeps the body's skin; the tint slot is
	// RaceMenu's and never either. Without a race default (empty paths) every
	// slot the complexion names counts as its own.
	inline ComplexionSlots SlotsOf(const std::array<std::string, kSlots>& a_complexion,
		const std::array<std::string, kSlots>& a_raceDefault)
	{
		ComplexionSlots out;
		for (std::size_t i = 0; i < kSlots; ++i) {
			const auto own = PlainPath(a_complexion[i]);
			if (i == kTintSlot || own.empty() || own == PlainPath(a_raceDefault[i])) {
				continue;
			}
			(IsSkinSlot(i) ? out.refused : out.taken).push_back(static_cast<int>(i));
		}
		return out;
	}

	// ---- invalid face morphs -------------------------------------------------

	// A base without face data holds the largest float in every face morph.
	// The game itself keeps that value in the last of the 19, which is no
	// slider, so that one is left.
	inline constexpr std::size_t kFaceMorphs = 19;
	inline constexpr std::size_t kUsedMorphs = kFaceMorphs - 1;

	inline bool ValidMorph(float a_v) { return std::isfinite(a_v) && std::abs(a_v) <= 1.0e4f; }

	inline int CleanMorphs(std::array<float, kFaceMorphs>& a_morphs)
	{
		int n = 0;
		for (std::size_t i = 0; i + 1 < a_morphs.size(); ++i) {
			if (!ValidMorph(a_morphs[i])) {
				a_morphs[i] = 0.0f;
				++n;
			}
		}
		return n;
	}

	// ---- the preset text -------------------------------------------------------
	//
	// The file RaceMenu wrote is edited in place, value by value: nothing else
	// in it is read, converted or written again, whatever its encoding.

	struct Span
	{
		std::size_t begin{ 0 };
		std::size_t end{ 0 };
	};

	namespace detail
	{
		inline std::size_t SkipSpace(std::string_view a_t, std::size_t a_i)
		{
			while (a_i < a_t.size() && (a_t[a_i] == ' ' || a_t[a_i] == '\t' || a_t[a_i] == '\r' || a_t[a_i] == '\n')) {
				++a_i;
			}
			return a_i;
		}

		// Past a string that starts at a_i, or npos.
		inline std::size_t SkipString(std::string_view a_t, std::size_t a_i)
		{
			for (++a_i; a_i < a_t.size(); ++a_i) {
				if (a_t[a_i] == '\\') {
					++a_i;
				} else if (a_t[a_i] == '"') {
					return a_i + 1;
				}
			}
			return std::string_view::npos;
		}

		// Past the value that starts at a_i, or npos.
		inline std::size_t SkipValue(std::string_view a_t, std::size_t a_i)
		{
			if (a_i >= a_t.size()) {
				return std::string_view::npos;
			}
			if (a_t[a_i] == '"') {
				return SkipString(a_t, a_i);
			}
			if (a_t[a_i] != '{' && a_t[a_i] != '[') {
				const auto from = a_i;
				while (a_i < a_t.size() && std::string_view(",]} \t\r\n").find(a_t[a_i]) == std::string_view::npos) {
					++a_i;
				}
				return a_i > from ? a_i : std::string_view::npos;
			}
			int depth = 0;
			while (a_i < a_t.size()) {
				const char c = a_t[a_i];
				if (c == '"') {
					a_i = SkipString(a_t, a_i);
					if (a_i == std::string_view::npos) {
						return a_i;
					}
					continue;
				}
				++a_i;
				if (c == '{' || c == '[') {
					++depth;
				} else if ((c == '}' || c == ']') && --depth == 0) {
					return a_i;
				}
			}
			return std::string_view::npos;
		}
	}

	// A member of the object that starts at a_object: its value, and where its
	// key starts in a_key.
	inline std::optional<Span> Member(std::string_view a_t, std::size_t a_object, std::string_view a_name, std::size_t* a_key = nullptr)
	{
		std::size_t i = detail::SkipSpace(a_t, a_object);
		if (i >= a_t.size() || a_t[i] != '{') {
			return std::nullopt;
		}
		++i;
		for (;;) {
			i = detail::SkipSpace(a_t, i);
			if (i >= a_t.size() || a_t[i] != '"') {
				return std::nullopt;
			}
			const std::size_t key = i;
			i = detail::SkipString(a_t, i);
			if (i == std::string_view::npos) {
				return std::nullopt;
			}
			const std::string_view name = a_t.substr(key + 1, i - key - 2);
			i = detail::SkipSpace(a_t, i);
			if (i >= a_t.size() || a_t[i] != ':') {
				return std::nullopt;
			}
			i = detail::SkipSpace(a_t, i + 1);
			const std::size_t end = detail::SkipValue(a_t, i);
			if (end == std::string_view::npos) {
				return std::nullopt;
			}
			if (name == a_name) {
				if (a_key) {
					*a_key = key;
				}
				return Span{ i, end };
			}
			i = detail::SkipSpace(a_t, end);
			if (i >= a_t.size() || a_t[i] != ',') {
				return std::nullopt;
			}
			++i;
		}
	}

	// Writes a_value (JSON text) as member a_name of the root's object
	// a_object, in place of the old one or as the first member.
	inline bool SetMember(std::string& a_text, std::string_view a_object, std::string_view a_name, const std::string& a_value)
	{
		const auto object = Member(a_text, 0, a_object);
		if (!object || a_text[object->begin] != '{') {
			return false;
		}
		if (const auto old = Member(a_text, object->begin, a_name)) {
			a_text.replace(old->begin, old->end - old->begin, a_value);
			return true;
		}
		const auto  first = detail::SkipSpace(a_text, object->begin + 1);
		std::string add = "\"" + std::string(a_name) + "\" : " + a_value;
		if (first < a_text.size() && a_text[first] != '}') {
			add += ",";
		}
		a_text.insert(object->begin + 1, add);
		return true;
	}

	// Takes a member out, with the comma that goes with it. Returns whether
	// the object is readable (the member may not have been there).
	inline bool DropMember(std::string& a_text, std::string_view a_object, std::string_view a_name)
	{
		const auto object = Member(a_text, 0, a_object);
		if (!object || a_text[object->begin] != '{') {
			return false;
		}
		std::size_t key = 0;
		const auto  old = Member(a_text, object->begin, a_name, &key);
		if (!old) {
			return true;
		}
		std::size_t begin = key;
		std::size_t end = detail::SkipSpace(a_text, old->end);
		if (end < a_text.size() && a_text[end] == ',') {
			++end;
		} else {
			end = old->end;
			std::size_t b = begin;
			while (b > 0 && detail::SkipSpace(a_text, b - 1) != b - 1) {
				--b;
			}
			if (b > 0 && a_text[b - 1] == ',') {
				begin = b - 1;
			}
		}
		a_text.erase(begin, end - begin);
		return true;
	}

	inline std::string Quote(std::string_view a_s)
	{
		std::string out = "\"";
		for (const char c : a_s) {
			if (c == '"' || c == '\\') {
				out.push_back('\\');
			}
			if (static_cast<unsigned char>(c) >= 0x20) {
				out.push_back(c);
			}
		}
		out.push_back('"');
		return out;
	}

	// A piece's offsets, addressed the way RaceMenu does: by the path of the
	// part's character-creation morph file.
	struct Sculpt
	{
		std::string                host;
		std::uint32_t              vertices{ 0 };
		const std::vector<Offset>* offsets{ nullptr };
	};

	inline std::string SculptJson(const std::vector<Sculpt>& a_list)
	{
		std::string out = "[";
		for (const auto& s : a_list) {
			if (!s.offsets || s.offsets->empty()) {
				continue;
			}
			out += out.size() > 1 ? "," : "";
			out += "{\"host\":" + Quote(s.host) + ",\"vertices\":" + std::to_string(s.vertices) + ",\"data\":[";
			bool first = true;
			for (const auto& o : *s.offsets) {
				out += first ? "[" : ",[";
				first = false;
				out += std::to_string(o.index) + "," + std::to_string(o.x) + "," + std::to_string(o.y) + "," + std::to_string(o.z) + "]";
			}
			out += "]}";
		}
		return out + "]";
	}

	// The sculpt of the preset, replaced whole: what RaceMenu wrote there is
	// what it held from the last load, which a_list already is.
	inline bool SetSculpt(std::string& a_text, const std::vector<Sculpt>& a_list)
	{
		return SetMember(a_text, "morphs", "sculptDivisor", std::to_string(kDivisor)) &&
		       SetMember(a_text, "morphs", "sculpt", SculptJson(a_list));
	}

	// ---- which pieces may be sculpted ----------------------------------------

	// RaceMenu keeps the offsets by morph file path, not by part: two worn
	// parts with one path would both get them, at vertices that are not
	// theirs. Such a path carries nothing.
	inline bool HostIsFree(const std::vector<std::string>& a_wornHosts, std::string_view a_host)
	{
		const std::string h = PlainPath(a_host);
		return !h.empty() &&
		       std::count_if(a_wornHosts.begin(), a_wornHosts.end(), [&](const std::string& a_o) { return PlainPath(a_o) == h; }) == 1;
	}

	// The vertex count in the head of a FaceGen morph file, or -1.
	inline int TriVertices(const std::array<char, 12>& a_head)
	{
		if (std::string_view(a_head.data(), 8) != "FRTRI003") {
			return -1;
		}
		std::uint32_t n = 0;
		for (int i = 3; i >= 0; --i) {
			n = (n << 8) | static_cast<unsigned char>(a_head[8 + static_cast<std::size_t>(i)]);
		}
		return n < 0x100000 ? static_cast<int>(n) : -1;
	}
}
