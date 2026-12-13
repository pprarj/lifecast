// NpcBodyData.h
// Lifecast
//
// The text and the arithmetic behind editing an NPC's body, and behind a
// preset on an NPC. What RaceMenu keeps of a body - overlays (node
// overrides), skin overrides, node transforms and body morphs - is four
// sections at the top of its preset file. Here they are moved from one file to
// another, compared, and read back as values; and here it is decided whether a
// preset was made for the character's race and sex (D420).
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include "Edit/NpcKeep.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace Lifecast::Edit::NpcBodyData
{
	using json = nlohmann::json;

	// The body's sections, as RaceMenu names them.
	inline constexpr std::array<const char*, 4> kSections{ "overrides", "skinOverrides", "transforms", "bodyMorphs" };

	// The mark a preset saved over an NPC carries: which race and sex it was
	// made for. RaceMenu reads its own members and leaves this one alone.
	inline constexpr const char* kMark = "lifecast";

	// ---- text ------------------------------------------------------------------

	// RaceMenu writes names byte by byte, in whatever encoding the game uses,
	// and the JSON reader refuses what is not UTF-8. Every byte above 0x7F is
	// widened to the two-byte form and comes back with Narrow.
	inline std::string Widen(std::string_view a_text)
	{
		std::string out;
		out.reserve(a_text.size());
		for (const char c : a_text) {
			const auto b = static_cast<unsigned char>(c);
			if (b < 0x80) {
				out.push_back(c);
			} else {
				out.push_back(static_cast<char>(0xC0 | (b >> 6)));
				out.push_back(static_cast<char>(0x80 | (b & 0x3F)));
			}
		}
		return out;
	}

	inline std::string Narrow(std::string_view a_text)
	{
		std::string out;
		out.reserve(a_text.size());
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const auto b = static_cast<unsigned char>(a_text[i]);
			if ((b == 0xC2 || b == 0xC3) && i + 1 < a_text.size()) {
				out.push_back(static_cast<char>(((b & 0x03) << 6) | (static_cast<unsigned char>(a_text[++i]) & 0x3F)));
			} else {
				out.push_back(a_text[i]);
			}
		}
		return out;
	}

	// Null when it does not read.
	inline json Parse(std::string_view a_text)
	{
		auto out = json::parse(Widen(a_text), nullptr, false);
		return out.is_discarded() ? json() : out;
	}

	// ---- members of the file's root -----------------------------------------------

	inline std::optional<std::string> RootMember(std::string_view a_text, std::string_view a_name)
	{
		const auto at = NpcKeep::Member(a_text, 0, a_name);
		if (!at) {
			return std::nullopt;
		}
		return std::string(a_text.substr(at->begin, at->end - at->begin));
	}

	// The member of one object of the root, as text.
	inline std::optional<std::string> MemberOf(std::string_view a_text, std::string_view a_object, std::string_view a_name)
	{
		const auto object = NpcKeep::Member(a_text, 0, a_object);
		if (!object || a_text[object->begin] != '{') {
			return std::nullopt;
		}
		const auto at = NpcKeep::Member(a_text, object->begin, a_name);
		if (!at) {
			return std::nullopt;
		}
		return std::string(a_text.substr(at->begin, at->end - at->begin));
	}

	inline bool IsObject(std::string_view a_text)
	{
		const auto i = NpcKeep::detail::SkipSpace(a_text, 0);
		return i < a_text.size() && a_text[i] == '{' && NpcKeep::detail::SkipValue(a_text, i) != std::string_view::npos;
	}

	// Writes a member of the root (JSON text), in place of the old one or as
	// the first. False when the text is not an object.
	inline bool SetRootMember(std::string& a_text, std::string_view a_name, const std::string& a_value)
	{
		if (!IsObject(a_text)) {
			return false;
		}
		if (const auto old = NpcKeep::Member(a_text, 0, a_name)) {
			a_text.replace(old->begin, old->end - old->begin, a_value);
			return true;
		}
		const auto  open = NpcKeep::detail::SkipSpace(a_text, 0);
		const auto  first = NpcKeep::detail::SkipSpace(a_text, open + 1);
		std::string add = "\"" + std::string(a_name) + "\" : " + a_value;
		if (first < a_text.size() && a_text[first] != '}') {
			add += ",";
		}
		a_text.insert(open + 1, add);
		return true;
	}

	// Takes a member of the root out, with its comma.
	inline bool DropRootMember(std::string& a_text, std::string_view a_name)
	{
		if (!IsObject(a_text)) {
			return false;
		}
		std::size_t key = 0;
		const auto  old = NpcKeep::Member(a_text, 0, a_name, &key);
		if (!old) {
			return true;
		}
		std::size_t begin = key;
		std::size_t end = NpcKeep::detail::SkipSpace(a_text, old->end);
		if (end < a_text.size() && a_text[end] == ',') {
			++end;
		} else {
			end = old->end;
			std::size_t b = begin;
			while (b > 0 && NpcKeep::detail::SkipSpace(a_text, b - 1) != b - 1) {
				--b;
			}
			if (b > 0 && a_text[b - 1] == ',') {
				begin = b - 1;
			}
		}
		a_text.erase(begin, end - begin);
		return true;
	}

	// The preset a_text with the body of a_from: the four sections replaced,
	// added or taken out, and nothing else touched. Loading a preset writes the
	// body it carries, so a preset that was kept (the save's, D392's) would put
	// back the body of the day it was written; with this it carries the body the
	// character has now. Empty when either text does not read.
	inline std::string BodyFrom(std::string a_text, std::string_view a_from)
	{
		if (!IsObject(a_text) || !IsObject(a_from)) {
			return {};
		}
		for (const auto* name : kSections) {
			const auto value = RootMember(a_from, name);
			if (value && *value != "null") {
				SetRootMember(a_text, name, *value);
			} else {
				DropRootMember(a_text, name);
			}
		}
		return a_text;
	}

	// The same with the skin left as a_text has it: a preset loaded on an NPC
	// brings its body and not its skin, which has to go on matching the neck
	// (D421).
	inline std::string BodyButSkin(const std::string& a_text, std::string a_from)
	{
		if (!IsObject(a_text) || !IsObject(a_from)) {
			return {};
		}
		const auto skin = RootMember(a_text, "skinOverrides");
		if (skin && *skin != "null") {
			SetRootMember(a_from, "skinOverrides", *skin);
		} else {
			DropRootMember(a_from, "skinOverrides");
		}
		return BodyFrom(a_text, a_from);
	}

	// The shape of a preset's face, as the texts of its "morphs": RaceMenu's
	// sliders, and the sculpt with its divisor (absent in old files, whose
	// sculpt is in plain numbers).
	struct Shape
	{
		std::string                custom{ "[]" };
		std::optional<std::string> sculpt;
		std::optional<std::string> divisor;
	};

	inline Shape ShapeOf(std::string_view a_text)
	{
		Shape out;
		if (auto v = MemberOf(a_text, "morphs", "custom"); v && v->starts_with('[')) {
			out.custom = std::move(*v);
		}
		if (auto v = MemberOf(a_text, "morphs", "sculpt"); v && v->starts_with('[')) {
			out.sculpt = std::move(*v);
			out.divisor = MemberOf(a_text, "morphs", "sculptDivisor");
		}
		return out;
	}

	inline bool SetCustom(std::string& a_text, const std::string& a_custom)
	{
		return NpcKeep::SetMember(a_text, "morphs", "custom", a_custom);
	}

	inline bool SetShape(std::string& a_text, const Shape& a_shape)
	{
		if (!SetCustom(a_text, a_shape.custom) || !NpcKeep::SetMember(a_text, "morphs", "sculpt", a_shape.sculpt.value_or("[]"))) {
			return false;
		}
		if (a_shape.divisor) {
			return NpcKeep::SetMember(a_text, "morphs", "sculptDivisor", *a_shape.divisor);
		}
		NpcKeep::DropMember(a_text, "morphs", "sculptDivisor");
		return true;
	}

	// ---- the body, as values ---------------------------------------------------------

	struct Value
	{
		int         type{ 0 };  // RaceMenu's: 2 string, 3 integer, 4 float, 5 bool
		double      number{ 0.0 };
		std::string text;

		bool operator==(const Value& a_o) const
		{
			if (text != a_o.text) {
				return false;
			}
			const double d = std::abs(number - a_o.number);
			return d <= 1.0e-4 || d <= 1.0e-4 * (std::abs(number) > std::abs(a_o.number) ? std::abs(number) : std::abs(a_o.number));
		}
	};

	struct Override  // one value of "overrides" or "skinOverrides"
	{
		std::string   node;            // overrides
		bool          firstPerson{ false };  // skinOverrides
		std::uint32_t slotMask{ 0 };   // skinOverrides
		std::uint32_t key{ 0 };
		std::int32_t  index{ -1 };
		Value         value;
	};

	struct Morph
	{
		std::string name, key;
		float       value{ 0.0f };
	};

	// Sections as maps, one entry per value: what is compared.
	using Flat = std::map<std::string, Value>;

	struct Body
	{
		bool                  read{ false };
		std::vector<Override> nodes;
		std::vector<Override> skin;
		std::vector<Morph>    morphs;
		std::array<Flat, 4>   flat;  // in the order of kSections
	};

	namespace detail
	{
		inline double Number(const json& a_v)
		{
			return a_v.is_number() ? a_v.get<double>() : a_v.is_boolean() ? (a_v.get<bool>() ? 1.0 : 0.0) : 0.0;
		}

		inline std::string Str(const json& a_o, const char* a_name)
		{
			const auto it = a_o.is_object() ? a_o.find(a_name) : a_o.end();
			return a_o.is_object() && it != a_o.end() && it->is_string() ? Narrow(it->get_ref<const std::string&>()) : std::string();
		}

		inline double Num(const json& a_o, const char* a_name, double a_else = 0.0)
		{
			if (!a_o.is_object()) {
				return a_else;
			}
			const auto it = a_o.find(a_name);
			return it != a_o.end() && (it->is_number() || it->is_boolean()) ? Number(*it) : a_else;
		}

		inline const json& List(const json& a_o, const char* a_name)
		{
			static const json kNone = json::array();
			if (!a_o.is_object()) {
				return kNone;
			}
			const auto it = a_o.find(a_name);
			return it != a_o.end() && it->is_array() ? *it : kNone;
		}

		inline Value ValueOf(const json& a_v)
		{
			Value out;
			out.type = static_cast<int>(Num(a_v, "type"));
			if (a_v.is_object()) {
				if (const auto it = a_v.find("data"); it != a_v.end()) {
					if (it->is_string()) {
						out.text = Narrow(it->get_ref<const std::string&>());
					} else {
						out.number = Number(*it);
					}
				}
			}
			return out;
		}
	}

	inline Body BodyOf(std::string_view a_text)
	{
		Body       out;
		const auto root = Parse(a_text);
		if (!root.is_object()) {
			return out;
		}
		out.read = true;
		using namespace detail;
		const auto tail = [](const json& a_v) {
			return "|" + std::to_string(static_cast<long long>(Num(a_v, "key"))) + "|" + std::to_string(static_cast<long long>(Num(a_v, "index", -1.0)));
		};
		for (const auto& n : List(root, "overrides")) {
			for (const auto& v : List(n, "values")) {
				Override o;
				o.node = Str(n, "node");
				o.key = static_cast<std::uint32_t>(Num(v, "key"));
				o.index = static_cast<std::int32_t>(Num(v, "index", -1.0));
				o.value = ValueOf(v);
				out.flat[0][o.node + tail(v)] = o.value;
				out.nodes.push_back(std::move(o));
			}
		}
		for (const auto& n : List(root, "skinOverrides")) {
			for (const auto& v : List(n, "values")) {
				Override o;
				o.firstPerson = Num(n, "firstPerson") != 0.0;
				o.slotMask = static_cast<std::uint32_t>(Num(n, "slotMask"));
				o.key = static_cast<std::uint32_t>(Num(v, "key"));
				o.index = static_cast<std::int32_t>(Num(v, "index", -1.0));
				o.value = ValueOf(v);
				out.flat[1][(o.firstPerson ? "1st|" : "3rd|") + std::to_string(o.slotMask) + tail(v)] = o.value;
				out.skin.push_back(std::move(o));
			}
		}
		for (const auto& n : List(root, "transforms")) {
			const std::string node = (Num(n, "firstPerson") != 0.0 ? "1st|" : "3rd|") + Str(n, "node");
			for (const auto& k : List(n, "keys")) {
				for (const auto& v : List(k, "values")) {
					out.flat[2][node + "|" + Str(k, "name") + tail(v)] = ValueOf(v);
				}
			}
		}
		for (const auto& n : List(root, "bodyMorphs")) {
			for (const auto& k : List(n, "keys")) {
				Morph m;
				m.name = Str(n, "name");
				m.key = Str(k, "key");
				m.value = static_cast<float>(Num(k, "value"));
				Value v;
				v.type = 4;
				v.number = m.value;
				out.flat[3][m.name + "|" + m.key] = v;
				out.morphs.push_back(std::move(m));
			}
		}
		return out;
	}

	struct Change
	{
		int         gained{ 0 }, lost{ 0 }, changed{ 0 };
		std::string first;  // the first entry that differs, for the log

		bool Any() const { return gained + lost + changed > 0; }
	};

	inline Change Compare(const Flat& a_before, const Flat& a_now)
	{
		Change out;
		const auto note = [&](const std::string& a_key) {
			if (out.first.empty()) {
				out.first = a_key;
			}
		};
		for (const auto& [k, v] : a_before) {
			const auto it = a_now.find(k);
			if (it == a_now.end()) {
				++out.lost;
				note(k);
			} else if (!(it->second == v)) {
				++out.changed;
				note(k);
			}
		}
		for (const auto& [k, v] : a_now) {
			if (!a_before.contains(k)) {
				++out.gained;
				note(k);
			}
		}
		return out;
	}

	struct Diff
	{
		bool                  read{ false };  // both sides were there to compare
		std::array<Change, 4> sections;

		bool Equal() const
		{
			for (const auto& s : sections) {
				if (s.Any()) {
					return false;
				}
			}
			return read;
		}
	};

	inline Diff Compare(const Body& a_before, const Body& a_now)
	{
		Diff out;
		out.read = a_before.read && a_now.read;
		for (std::size_t i = 0; i < kSections.size() && out.read; ++i) {
			out.sections[i] = Compare(a_before.flat[i], a_now.flat[i]);
		}
		return out;
	}

	// "equal", "DIFFERS: overrides +3 -0 ~1 (Body [Ovl0]|9|0); ..." or
	// "not compared".
	inline std::string Describe(const Diff& a_d)
	{
		if (!a_d.read) {
			return "not compared (one of the two could not be read)";
		}
		std::string out;
		for (std::size_t i = 0; i < kSections.size(); ++i) {
			const auto& s = a_d.sections[i];
			if (s.Any()) {
				out += (out.empty() ? "DIFFERS: " : "; ") + std::string(kSections[i]) + " +" + std::to_string(s.gained) + " -" +
				       std::to_string(s.lost) + " ~" + std::to_string(s.changed) + " (" + s.first + ")";
			}
		}
		return out.empty() ? "equal" : out;
	}

	// ---- whose preset is it (D420) ------------------------------------------------------

	// What is known of one head part the preset names.
	struct PartFacts
	{
		bool known{ false };   // the game has it
		bool isFace{ false };
		bool male{ false };
		bool female{ false };
		bool raceOk{ false };  // its list of races has the character's
	};

	enum class Verdict
	{
		kFits,
		kOtherSex,
		kOtherRace,
		kUnknown,  // none of its parts is in the game: nothing to judge by
	};

	// A preset file says neither race nor sex, so its parts answer for it: the
	// face part, which every race and sex has its own list for, and when the
	// preset names none (or one the game does not have) any other part that
	// cannot be this character's.
	inline Verdict Judge(const std::vector<PartFacts>& a_parts, bool a_female)
	{
		const auto one = [&](const PartFacts& a_p) {
			if ((a_p.male || a_p.female) && !(a_female ? a_p.female : a_p.male)) {
				return Verdict::kOtherSex;
			}
			return a_p.raceOk ? Verdict::kFits : Verdict::kOtherRace;
		};
		for (const auto& p : a_parts) {
			if (p.known && p.isFace) {
				return one(p);
			}
		}
		bool any = false;
		for (const auto& p : a_parts) {
			if (!p.known) {
				continue;
			}
			any = true;
			if (const auto v = one(p); v != Verdict::kFits) {
				return v;
			}
		}
		return any ? Verdict::kFits : Verdict::kUnknown;
	}

	// The mark, when there is one, answers without a guess.
	struct Mark
	{
		std::string race;  // "Plugin.esm|00XXXX"
		bool        female{ false };
	};

	inline std::string MarkJson(const Mark& a_mark)
	{
		return "{\"race\":" + NpcKeep::Quote(a_mark.race) + ",\"female\":" + (a_mark.female ? "true" : "false") + "}";
	}

	inline std::optional<Mark> MarkOf(const json& a_root)
	{
		if (!a_root.is_object()) {
			return std::nullopt;
		}
		const auto it = a_root.find(kMark);
		if (it == a_root.end() || !it->is_object()) {
			return std::nullopt;
		}
		const auto sex = it->find("female");
		Mark       out;
		out.race = detail::Str(*it, "race");
		if (out.race.empty() || sex == it->end() || !sex->is_boolean()) {
			return std::nullopt;
		}
		out.female = sex->get<bool>();
		return out;
	}

	inline Verdict Judge(const Mark& a_mark, const std::string& a_race, bool a_female)
	{
		return a_mark.female != a_female ? Verdict::kOtherSex : NpcKeep::SameName(a_mark.race, a_race) ? Verdict::kFits : Verdict::kOtherRace;
	}

	// What the player reads on the panel; empty when the preset fits.
	inline const char* Text(Verdict a_v)
	{
		switch (a_v) {
		case Verdict::kOtherSex:
			return "This preset was made for the other sex, so it cannot go on this character.";
		case Verdict::kOtherRace:
			return "This preset was made for another race, so it cannot go on this character.";
		case Verdict::kUnknown:
			return "None of this preset's head parts are installed, so its race cannot be checked. It was not applied.";
		case Verdict::kFits:
			break;
		}
		return "";
	}

	// ---- what a preset says of the face -------------------------------------------------

	struct PresetPart
	{
		std::string   plugin;  // and the id in it; or
		std::uint32_t id{ 0 };
		std::string   editorId;
	};

	struct PresetFace
	{
		bool                                 read{ false };
		std::vector<PresetPart>              parts;
		std::optional<std::array<float, 19>> morphs;
		std::optional<std::array<int, 4>>    types;
		std::optional<float>                 weight;
		std::optional<std::uint32_t>         hairRgb;
		std::optional<Mark>                  mark;
	};

	inline std::pair<std::string, std::uint32_t> Identifier(std::string_view a_text);

	inline PresetFace FaceOf(std::string_view a_text)
	{
		using namespace detail;
		PresetFace out;
		const auto root = Parse(a_text);
		if (!root.is_object()) {
			return out;
		}
		out.read = true;
		out.mark = MarkOf(root);
		std::map<std::uint32_t, std::string> mods;
		for (const auto& m : List(root, "mods")) {
			mods.emplace(static_cast<std::uint32_t>(Num(m, "index")), Str(m, "name"));
		}
		for (const auto& p : List(root, "headParts")) {
			PresetPart part;
			if (p.is_object() && p.contains("formIdentifier")) {
				const auto text = Str(p, "formIdentifier");
				std::tie(part.plugin, part.id) = Identifier(text);
				if (part.plugin.empty() && text.find('|') == std::string::npos) {
					part.editorId = text;
				}
			} else {
				const auto id = static_cast<std::uint32_t>(Num(p, "formId"));
				const bool light = (id >> 24) == 0xFE;
				if (const auto it = mods.find(light ? id >> 12 : id >> 24); it != mods.end()) {
					part.plugin = it->second;
					part.id = id & (light ? 0xFFFu : 0xFFFFFFu);
				}
			}
			out.parts.push_back(std::move(part));
		}
		if (const auto it = root.find("morphs"); it != root.end() && it->is_object()) {
			if (const auto d = it->find("default"); d != it->end() && d->is_object()) {
				const auto& morphs = List(*d, "morphs");
				if (!morphs.empty()) {
					out.morphs.emplace();
					for (std::size_t i = 0; i < out.morphs->size() && i < morphs.size(); ++i) {
						(*out.morphs)[i] = static_cast<float>(Number(morphs[i]));
					}
				}
				const auto& types = List(*d, "presets");
				if (!types.empty()) {
					out.types.emplace();
					for (std::size_t i = 0; i < out.types->size() && i < types.size(); ++i) {
						// "none" is written as 255, or as the 32-bit -1
						const double v = Number(types[i]);
						(*out.types)[i] = v < 0.0 || v >= 255.0 ? -1 : static_cast<int>(v);
					}
				}
			}
		}
		if (const auto it = root.find("actor"); it != root.end() && it->is_object()) {
			if (it->contains("weight")) {
				out.weight = static_cast<float>(Num(*it, "weight"));
			}
			if (it->contains("hairColor")) {
				out.hairRgb = static_cast<std::uint32_t>(Num(*it, "hairColor")) & 0xFFFFFFu;
			}
		}
		return out;
	}

	// "Plugin.esm|00ABCD" as its two halves; the plugin empty when it does not
	// read.
	inline std::pair<std::string, std::uint32_t> Identifier(std::string_view a_text)
	{
		const auto bar = a_text.find('|');
		if (bar == std::string_view::npos || bar == 0 || bar + 1 >= a_text.size()) {
			return {};
		}
		std::uint32_t id = 0;
		for (const char c : a_text.substr(bar + 1)) {
			const auto lower = static_cast<char>(c | 0x20);
			const int  digit = c >= '0' && c <= '9' ? c - '0' : lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
			if (digit < 0) {
				return {};
			}
			id = (id << 4) | static_cast<std::uint32_t>(digit);
		}
		return { std::string(a_text.substr(0, bar)), id };
	}
}
