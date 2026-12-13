// FilmSliders.cpp
// Lifecast

#include "Edit/FilmSliders.h"

#include "Core/SkeeLink.h"
#include "Edit/EditedActor.h"
#include "Edit/FilmRows.h"
#include "Edit/NpcBody.h"
#include "Edit/NpcKeep.h"
#include "Edit/NpcShape.h"
#include "Edit/NpcSliders.h"
#include "Edit/Session.h"
#include "Panel/Bridge.h"
#include "Panel/Panel.h"
#include "Panel/RaceMenuFilm.h"

namespace Lifecast::Edit::FilmSliders
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using json = nlohmann::json;

		constexpr auto kPanels = "_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance";
		constexpr auto kItems = "_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.itemList";

		constexpr int kEntryRace = 1;
		constexpr int kEntrySlider = 2;
		// RaceMenu numbers the sliders a mod registers from here up.
		constexpr double kModSliderBase = 1000.0;
		constexpr auto   kMorphCallback = "ChangeDoubleMorph";

		// RaceMenu's own slider sends its mod event at most once per 100 ms
		// while it is dragged. A mod's script answers each one by rebuilding
		// the body, so the page's faster stream is held to the same gap here;
		// the value that ends a gesture is never held back.
		constexpr auto kEventGap = std::chrono::milliseconds(100);
		constexpr auto kWatchGap = std::chrono::seconds(1);

		// A position outside this is not a value (a fresh character's face
		// holds FLT_MAX for a moment).
		constexpr double kPlausible = 1.0e4;

		struct Tab
		{
			std::string   id;  // text for a tab by bit, textFilter for a tab by key
			std::string   text;
			std::string   label;
			std::string   key;
			std::uint32_t flag = 0;
		};

		struct Entry
		{
			std::string   k;
			std::string   cb;
			std::string   text;
			std::string   label;
			const char*   kind = "";
			std::string   tab;
			int           tabCount = 0;
			double        min = 0;
			double        max = 0;
			double        step = 0;
			double        value = 0;
			bool          hasValue = false;
			std::uint32_t at = 0;  // index in _entryList when last read
			int           rep = 1;  // which of the rows with this text and callback (FilmRows.h)
			NpcShape::Route route;  // what it writes, over an NPC (D427)
		};

		// Everything below is touched on the UI thread only, except where a
		// lock says otherwise.
		std::vector<Tab>                        g_tabs;
		std::vector<Entry>                      g_entries;
		std::unordered_map<std::string, size_t> g_byKey;
		std::size_t                             g_shape = 0;  // which keys, in which order
		bool                                    g_ready = false;
		std::unordered_map<std::string, std::string> g_labels;  // translation cache

		struct Pending
		{
			std::string k;
			double      value = 0;
			bool        final = false;
			bool        back = false;  // from the history, not from the hand
		};
		// Over the player one value per slider, the last. Over an NPC in the
		// order they came: an undo of several steps is several values at once,
		// and a "Reset" among them counts on it; a drag's stream is still one.
		std::mutex           g_lock;
		std::vector<Pending> g_pending;
		bool                 g_queued = false;

		// Over an NPC: the value the gesture under way started from, the "Reset"
		// row's own history, and the mod tabs already said to be unknown.
		std::unordered_map<std::string, float>  g_from;
		NpcShape::ResetTrail<NpcBody::Values>   g_reset;
		std::set<std::string>                   g_unknown;

		// Per key: when the mod event was last sent, and how many values the
		// gesture has had, so a drag logs its first value and its last.
		std::unordered_map<std::string, std::pair<Clock::time_point, int>> g_sent;

		Clock::time_point g_looked{};
		std::atomic<bool> g_watching = false;

		struct Counts
		{
			int       sets = 0;
			int       censuses = 0;
			long long censusMax = 0;
			int       watches = 0;
			long long watchMax = 0;
		};
		Counts g_counts;

		long long Since(Clock::time_point a_t0)
		{
			return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - a_t0).count();
		}

		std::string Str(const RE::GFxValue& a_obj, const char* a_name)
		{
			RE::GFxValue v;
			return a_obj.GetMember(a_name, &v) && v.IsString() ? std::string(v.GetString()) : std::string();
		}

		bool Num(const RE::GFxValue& a_obj, const char* a_name, double& a_out)
		{
			RE::GFxValue v;
			if (a_obj.GetMember(a_name, &v) && v.IsNumber()) {
				a_out = v.GetNumber();
				return true;
			}
			return false;
		}

		RE::GFxMovieView* Movie()
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu(RE::RaceSexMenu::MENU_NAME) : nullptr;
			return menu ? menu->uiMovie.get() : nullptr;
		}

		// The film shows a list's entries at "_entryList", not at the public
		// name its ActionScript reads them by.
		bool Entries(RE::GFxMovieView* a_movie, const char* a_list, RE::GFxValue& a_listOut, RE::GFxValue& a_out)
		{
			const auto where = std::string(kPanels) + "." + a_list;
			if (!a_movie->GetVariable(&a_listOut, where.c_str()) || !a_listOut.IsObject()) {
				return false;
			}
			return (a_listOut.GetMember("_entryList", &a_out) && a_out.IsArray()) ||
			       (a_listOut.GetMember("entryList", &a_out) && a_out.IsArray());
		}

		// skyui.util.Translator.translate, the film's own: a "$" label comes
		// back as RaceMenu draws it. Every text is asked once per game.
		std::string Label(RE::GFxMovieView* a_movie, const std::string& a_text)
		{
			if (a_text.empty() || a_text[0] != '$') {
				return a_text;
			}
			if (const auto hit = g_labels.find(a_text); hit != g_labels.end()) {
				return hit->second;
			}
			std::string  out;
			RE::GFxValue tr;
			if (a_movie->GetVariable(&tr, "_global.skyui.util.Translator") && !tr.IsUndefined() && !tr.IsNull()) {
				RE::GFxValue arg;
				a_movie->CreateString(&arg, a_text.c_str());
				RE::GFxValue res;
				if (tr.Invoke("translate", &res, &arg, 1) && res.IsString()) {
					out = res.GetString();
				}
			}
			// No translation: the key without its "$" is still readable, and
			// it is not cached, so the next census asks again.
			if (out.empty() || out == a_text) {
				return a_text.substr(1);
			}
			g_labels.emplace(a_text, out);
			return out;
		}

		std::vector<std::string> TextFilters(const RE::GFxValue& a_entry)
		{
			std::vector<std::string> out;
			RE::GFxValue             tf;
			if (a_entry.GetMember("textFilters", &tf) && tf.IsArray()) {
				const auto n = tf.GetArraySize();
				for (std::uint32_t i = 0; i < n; ++i) {
					RE::GFxValue s;
					if (tf.GetElement(i, &s) && s.IsString() && *s.GetString() != '\0') {
						out.emplace_back(s.GetString());
					}
				}
			}
			return out;
		}

		std::vector<Tab> ReadTabs(RE::GFxMovieView* a_movie)
		{
			std::vector<Tab> tabs;
			RE::GFxValue     list, cats;
			if (!Entries(a_movie, "categoryList", list, cats)) {
				return tabs;
			}
			const auto n = cats.GetArraySize();
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::GFxValue c;
				if (!cats.GetElement(i, &c) || !c.IsObject()) {
					continue;
				}
				Tab t;
				t.text = Str(c, "text");
				t.key = Str(c, "textFilter");
				double flag = 0;
				Num(c, "flag", flag);
				t.flag = flag > 0 ? static_cast<std::uint32_t>(flag) : 0;
				// The "all" tab carries every bit at once: it is every tab, not one.
				if (t.key.empty() && (t.flag == 0 || (t.flag & (t.flag - 1)) != 0)) {
					continue;
				}
				t.id = t.key.empty() ? t.text : t.key;
				t.label = Label(a_movie, t.text);
				tabs.push_back(std::move(t));
			}
			return tabs;
		}

		const char* KindOf(const std::string& a_text, double a_id, double a_min, double a_step)
		{
			if (a_id >= kModSliderBase) {
				return "plugin";
			}
			if (a_text.empty() || a_text[0] != '$') {
				return "engine";
			}
			return (a_min == 0.0 && a_step == 1.0) ? "skee-whole" : "skee";
		}

		bool Taken(int a_type, const std::string& a_cb, bool a_hasID, double a_id)
		{
			return a_type == kEntrySlider && (a_cb == kMorphCallback || (a_hasID && a_id >= kModSliderBase));
		}

		std::size_t Mix(std::size_t a_h, const std::string& a_s)
		{
			return a_h ^ (std::hash<std::string>{}(a_s) + 0x9e3779b97f4a7c15ULL + (a_h << 6) + (a_h >> 2));
		}

		bool Usable(double a_v) { return std::isfinite(a_v) && std::abs(a_v) <= kPlausible; }

		json ValueOf(const Entry& a_e) { return a_e.hasValue ? json(a_e.value) : json(nullptr); }

		json Message()
		{
			auto tabs = json::array();
			for (const auto& t : g_tabs) {
				tabs.push_back({ { "id", t.id }, { "text", t.text }, { "label", t.label }, { "key", t.key },
					{ "flag", t.flag } });
			}
			auto sliders = json::array();
			for (const auto& e : g_entries) {
				sliders.push_back({ { "k", e.k }, { "text", e.text }, { "label", e.label }, { "kind", e.kind },
					{ "tab", e.tab }, { "min", e.min }, { "max", e.max }, { "step", e.step }, { "value", ValueOf(e) } });
			}
			return { { "ready", g_ready }, { "tabs", std::move(tabs) }, { "sliders", std::move(sliders) } };
		}

		// ---- over an NPC (D389, D427) ----

		// The keyed tabs, in the list's shape: over an NPC which tabs there are
		// decides which rows are made, and a mod that adds sliders for one sex
		// only has its tab there without a single one.
		std::size_t MixTabs(std::size_t a_shape, const std::vector<Tab>& a_tabs)
		{
			for (const auto& t : a_tabs) {
				if (!t.key.empty()) {
					a_shape = Mix(a_shape, t.key);
				}
			}
			return a_shape;
		}

		// What the NPC holds now, each part read once.
		class NpcNow
		{
		public:
			RE::Actor*  actor = EditedActor::Get();
			RE::TESNPC* base = EditedActor::Base();

			float Scale(const char* a_node)
			{
				if (!_scales) {
					_scales = NpcBody::Scales(actor, base, NpcShape::kScaleKey);
				}
				const auto it = _scales->find(a_node);
				return it != _scales->end() ? it->second : 1.0f;
			}

			float Morph(const char* a_key, const char* a_name)
			{
				auto& m = _morphs[a_key];
				if (!m) {
					m = NpcBody::Morphs(actor, a_key);
				}
				const auto it = m->find(a_name);
				return it != m->end() ? it->second : 0.0f;
			}

			// False when the NPC has no such value (no face data).
			bool Of(const Entry& a_x, double& a_out)
			{
				switch (a_x.route.to) {
				case NpcShape::To::kFace:
					if (const int m = NpcSliders::MorphIndex(a_x.text); m >= 0 && base && base->faceData) {
						const float v = base->faceData->morphs[m];
						a_out = NpcKeep::ValidMorph(v) ? v : 0.0f;  // a base without face data holds the largest float (D392)
						return true;
					}
					return false;
				case NpcShape::To::kScale:
					a_out = Scale(a_x.route.name);
					return true;
				case NpcShape::To::kMorph:
					a_out = Morph(a_x.route.key, a_x.route.name);
					return true;
				case NpcShape::To::kReset:
					a_out = g_reset.At();
					return true;
				}
				return false;
			}

		private:
			std::optional<NpcBody::Values>                                  _scales;
			std::unordered_map<std::string, std::optional<NpcBody::Values>> _morphs;
		};

		// The rows over an NPC: of the film's list only the game's face morphs;
		// its body rows come from what the DLL knows how to write (NpcShape), in
		// the film's own tabs. The film's positions are the player's, so every
		// value is read from the NPC. Only tabs that hold a row are kept.
		void NpcList(RE::GFxMovieView* a_movie, std::vector<Tab>& a_tabs, std::vector<Entry>& a_entries,
			std::unordered_map<std::string, size_t>& a_byKey)
		{
			NpcNow             now;
			const bool         female = now.base && now.base->GetSex() == RE::SEX::kFemale;
			const std::size_t  listed = a_entries.size();
			std::vector<Entry> kept;
			std::string        names;
			for (auto& x : a_entries) {
				if (NpcSliders::Keeps(x.kind, x.k, x.text)) {
					x.route = {};
					names += fmt::format("{}'{}'", names.empty() ? "" : ", ", x.text);
					kept.push_back(std::move(x));
				}
			}
			const std::size_t face = kept.size();

			std::vector<NpcShape::Row> rows;
			std::size_t                scales = 0;
			std::string                bodyTab;
			for (const auto& t : a_tabs) {
				if (t.key.empty()) {
					continue;
				}
				if (t.key == NpcShape::kScaleTab) {
					NpcShape::AddScales(
						rows, female, [&](const char* a_node) { return NpcBody::HasNode(now.actor, a_node); },
						[&](const char* a_node) { return now.Scale(a_node); });
					scales = rows.size();
				} else if (const auto* known = NpcShape::TabOf(t.key, t.text)) {
					const auto before = rows.size();
					NpcShape::AddMorphs(rows, *known, female, [&](const char* a_name) { return now.Morph(known->morphKey, a_name); });
					if (rows.size() > before) {
						bodyTab += fmt::format("{}\"{}\"", bodyTab.empty() ? " in " : ", ", t.label);
					}
				} else if (g_unknown.insert(t.key).second) {
					spdlog::info("[sliders] NPC mode: tab \"{}\" ({}) is not known here - hidden", t.label, t.key);
				}
			}
			std::string set;
			for (auto& r : rows) {
				Entry x;
				x.cb = std::move(r.callback);
				x.text = std::move(r.text);
				x.k = x.text + "|" + x.cb;
				x.label = Label(a_movie, x.text);
				x.kind = "plugin";
				x.tab = r.tab;
				x.tabCount = 1;
				// Rounded: 0.01f as a double is not 0.01, and the page snaps to it.
				x.min = std::round(r.min * 100.0) / 100.0;
				x.max = std::round(r.max * 100.0) / 100.0;
				x.step = std::round(r.step * 100.0) / 100.0;
				x.route = r.route;
				if (r.route.to != NpcShape::To::kReset && !NpcShape::IsNeutral(r.route.to, r.value)) {
					set += fmt::format("{}\"{}\" {:.3f}", set.empty() ? "" : ", ", r.route.name, r.value);
				}
				kept.push_back(std::move(x));
			}

			std::set<std::string> used;
			a_byKey.clear();
			for (std::size_t i = 0; i < kept.size(); ++i) {
				auto& x = kept[i];
				x.hasValue = now.Of(x, x.value);
				used.insert(x.tab);
				a_byKey.emplace(x.k, i);
			}
			std::erase_if(a_tabs, [&](const Tab& t) { return !used.contains(t.id); });

			spdlog::info("[sliders] NPC mode: {} of {} entries of the film kept (face), scales {}, body morphs {}{}, values of {}; set: {}",
				face, listed, scales, rows.size() - scales, bodyTab, EditedActor::Who(now.actor), set.empty() ? std::string("none") : set);
			spdlog::info("[sliders] NPC mode kept: {}", names.empty() ? std::string("none") : names);
			a_entries = std::move(kept);
		}

		// Every row read again from the NPC; what moved goes to the page. A
		// preset, OBody and "Reset" change values no row sent. Returns how many.
		int NpcReread(const char* a_why)
		{
			NpcNow now;
			json   values = json::object();
			int    moved = 0;
			for (auto& x : g_entries) {
				if (const auto it = g_sent.find(x.k); it != g_sent.end() && it->second.second > 0) {
					continue;  // under the hand: its last value may not be written yet
				}
				double     v = 0;
				const bool has = now.Of(x, v);
				if (has != x.hasValue || (has && std::abs(v - x.value) > 1e-6)) {
					x.hasValue = has;
					x.value = v;
					values[x.k] = ValueOf(x);
					++moved;
				}
			}
			if (moved > 0) {
				spdlog::info("[sliders] NPC values read again ({}): {} moved on {}", a_why, moved, EditedActor::Who(now.actor));
				Panel::Bridge::Send("slider-values", { { "values", std::move(values) } });
			}
			return moved;
		}

		// The mod's own "Reset", and the history walking over it.
		void NpcReset(Entry& a_x, RE::Actor* a_actor, double a_value, bool a_back)
		{
			using Act = NpcShape::ResetTrail<NpcBody::Values>::Act;
			const char* key = a_x.route.key;
			switch (g_reset.Take(static_cast<float>(a_value), a_back)) {
			case Act::kClear: {
				std::size_t others = 0;
				auto        was = NpcBody::Morphs(a_actor, key, &others);
				const auto  n = was.size();
				if (Core::SkeeLink::ClearBodyMorphKey(a_actor, key)) {
					Core::SkeeLink::UpdateBodyMorphs(a_actor);
					g_reset.Cleared(std::move(was));
					spdlog::info("[sliders] NPC reset key {} on {}: {} cleared, {} of other keys kept", key, EditedActor::Who(a_actor), n, others);
				}
				break;
			}
			case Act::kRestore:
				for (const auto& [name, v] : g_reset.Taken()) {
					Core::SkeeLink::SetBodyMorph(a_actor, name.c_str(), key, v);
				}
				Core::SkeeLink::UpdateBodyMorphs(a_actor);
				spdlog::info("[sliders] NPC reset undone key {} on {}: {} put back", key, EditedActor::Who(a_actor), g_reset.Taken().size());
				break;
			case Act::kNothing:
				break;
			}
			a_x.value = g_reset.At();
			a_x.hasValue = true;
			Panel::Bridge::Send("slider-values", { { "values", { { a_x.k, ValueOf(a_x) } } } });
			NpcReread("after Reset");
		}

		// D427: a node's scale or a body morph, written under the key of the mod
		// the slider belongs to. The face is not rebuilt for it (D392).
		void NpcWrite(Entry& a_x, double a_value, bool a_final, bool a_back)
		{
			auto* actor = EditedActor::Get();
			auto* base = EditedActor::Base();
			if (!actor || !base) {
				spdlog::warn("[sliders] set '{}' over an NPC: the character is gone - nothing written", a_x.k);
				return;
			}
			const auto& r = a_x.route;
			if (r.to == NpcShape::To::kReset) {
				if (a_final) {
					++g_counts.sets;
					NpcReset(a_x, actor, a_value, a_back);
				}
				return;
			}

			const bool scale = r.to == NpcShape::To::kScale;
			const auto held = [&]() { return scale ? NpcBody::Scales(actor, base, r.key) : NpcBody::Morphs(actor, r.key); };
			float      v = NpcShape::Held(static_cast<float>(a_value), static_cast<float>(a_x.min), static_cast<float>(a_x.max));
			if (NpcShape::IsNeutral(r.to, v)) {
				v = NpcShape::Neutral(r.to);
			}

			// The same gap a mod's script gets over the player: the body is
			// redrawn by each one. The value that ends the gesture always goes.
			const auto now = Clock::now();
			auto&      sent = g_sent[a_x.k];
			const int  step = ++sent.second;
			if (step == 1) {
				const auto was = held();
				const auto it = was.find(r.name);
				g_from[a_x.k] = it != was.end() ? it->second : NpcShape::Neutral(r.to);
			}
			a_x.value = v;
			a_x.hasValue = true;
			if (!a_final && step > 1 && now - sent.first < kEventGap) {
				return;
			}
			sent.first = now;
			const bool written = scale ? NpcBody::SetScale(actor, base, r.name, r.key, v, a_final) :
			                             Core::SkeeLink::SetBodyMorph(actor, r.name, r.key, v) && Core::SkeeLink::UpdateBodyMorphs(actor);
			++g_counts.sets;
			if (!a_final) {
				return;
			}
			sent.second = 0;
			const auto after = held();
			const auto it = after.find(r.name);
			spdlog::info("[sliders] NPC {} \"{}\" key {} on {}: {:.3f} -> {:.3f}, RaceMenu holds {}{}", scale ? "scale" : "morph", r.name, r.key,
				EditedActor::Who(actor), g_from[a_x.k], v, it != after.end() ? fmt::format("{:.3f}", it->second) : std::string("no entry"),
				written ? "" : " - NOT written");
			a_x.value = it != after.end() ? it->second : NpcShape::Neutral(r.to);
			Panel::Bridge::Send("slider-values", { { "values", { { a_x.k, ValueOf(a_x) } } } });
		}

		// The whole read: tabs, every entry, labels. Replaces the model and sends
		// it. a_why goes to the log.
		void Census(const std::string& a_why)
		{
			const auto t0 = Clock::now();
			auto*      movie = Movie();
			RE::GFxValue list, items;
			if (!movie || !Entries(movie, "itemList", list, items)) {
				spdlog::info("[sliders] census ({}): no film list yet{}", a_why,
					g_ready ? " - the page keeps the last one" : "");
				return;
			}

			std::vector<Tab>                        tabs = ReadTabs(movie);
			std::vector<Entry>                      entries;
			std::unordered_map<std::string, size_t> byKey;
			FilmRows::Namer                         names;
			std::map<std::string, int>              leftOut;
			std::map<std::string, int>              byKind;
			std::map<std::string, int>              byTab;
			int                                     noTab = 0;
			int                                     twoTabs = 0;
			std::size_t                             shape = 0;

			const auto n = items.GetArraySize();
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::GFxValue e;
				if (!items.GetElement(i, &e) || !e.IsObject()) {
					continue;
				}
				double typeD = -1, id = -1;
				Num(e, "type", typeD);
				const int  type = static_cast<int>(typeD);
				const auto cb = Str(e, "callbackName");
				const bool hasID = Num(e, "sliderID", id);
				if (!Taken(type, cb, hasID, id)) {
					if (type == kEntrySlider) {
						++leftOut[cb.empty() ? "(no callback)" : cb];
					} else if (type == kEntryRace) {
						++leftOut["race"];
					}
					continue;
				}

				Entry x;
				x.cb = cb;
				x.text = Str(e, "text");
				x.at = i;
				Num(e, "sliderMin", x.min);
				Num(e, "sliderMax", x.max);
				if (!Num(e, "interval", x.step) || !(x.step > 0)) {
					// Drawn by the film without snapping; RaceMenu's own default is
					// a hundredth of the range.
					x.step = x.max > x.min ? (x.max - x.min) / 100.0 : 0.01;
				}
				double pos = 0;
				x.hasValue = Num(e, "position", pos) && Usable(pos);
				x.value = x.hasValue ? pos : 0;
				x.kind = KindOf(x.text, hasID ? id : -1, x.min, x.step);
				x.label = Label(movie, x.text);

				auto name = names.Next(x.text, cb);
				x.k = std::move(name.k);
				x.rep = name.rep;

				double filterFlag = 0;
				const bool hasFlag = Num(e, "filterFlag", filterFlag);
				const auto filters = TextFilters(e);
				for (const auto& t : tabs) {
					const bool byBit = hasFlag && t.flag != 0 && t.key.empty() &&
					                   (static_cast<std::uint32_t>(filterFlag) & t.flag) != 0;
					const bool byText = !t.key.empty() && std::find(filters.begin(), filters.end(), t.key) != filters.end();
					if (byBit || byText) {
						if (x.tabCount++ == 0) {
							x.tab = t.id;
						}
					}
				}
				if (x.tabCount == 0) {
					++noTab;
				} else {
					++byTab[x.tab];
					twoTabs += x.tabCount > 1 ? 1 : 0;
				}
				++byKind[x.kind];
				shape = Mix(shape, x.k);
				byKey.emplace(x.k, entries.size());
				entries.push_back(std::move(x));
			}

			if (EditedActor::IsNpc()) {
				shape = MixTabs(shape, tabs);
				NpcList(movie, tabs, entries, byKey);
			}

			g_tabs = std::move(tabs);
			g_entries = std::move(entries);
			g_byKey = std::move(byKey);
			g_shape = shape;
			g_ready = true;

			const auto us = Since(t0);
			++g_counts.censuses;
			g_counts.censusMax = (std::max)(g_counts.censusMax, us);

			const auto kindN = [&](const char* k) {
				const auto it = byKind.find(k);
				return it == byKind.end() ? 0 : it->second;
			};
			std::string out;
			int         outN = 0;
			for (const auto& [cb, c] : leftOut) {
				out += fmt::format("{}{}={}", out.empty() ? "" : ", ", cb, c);
				outN += c;
			}
			spdlog::info("[sliders] census ({}): {} list entries, {} sliders (engine {}, skee {}, skee whole {}, "
						 "plugin {}) in {} tabs, {} us; left out {}: {}",
				a_why, n, g_entries.size(), kindN("engine"), kindN("skee"), kindN("skee-whole"), kindN("plugin"),
				g_tabs.size(), us, outN, out.empty() ? "none" : out);
			std::string tabsLine;
			for (const auto& t : g_tabs) {
				const auto it = byTab.find(t.id);
				tabsLine += fmt::format("{}'{}'={}", tabsLine.empty() ? "" : ", ", t.id, it == byTab.end() ? 0 : it->second);
			}
			spdlog::info("[sliders] by tab: {}; in no tab {}; in more than one tab {} (drawn in the first)", tabsLine,
				noTab, twoTabs);

			Panel::Bridge::Send("sliders", Message());
		}

		// The cheap read: which keys, in which order, and every position. A
		// different key set is a new list - census. Otherwise only the values
		// that moved go to the page. Returns how many moved.
		int Watch(const char* a_why, bool a_logQuiet)
		{
			const auto   t0 = Clock::now();
			auto*        movie = Movie();
			RE::GFxValue list, items;
			if (!movie || !Entries(movie, "itemList", list, items)) {
				return 0;
			}
			FilmRows::Namer names;
			std::size_t     shape = 0;
			std::vector<std::pair<size_t, double>> seen;
			std::vector<size_t>                    lost;
			const auto                             n = items.GetArraySize();
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::GFxValue e;
				if (!items.GetElement(i, &e) || !e.IsObject()) {
					continue;
				}
				double typeD = -1, id = -1;
				Num(e, "type", typeD);
				const auto cb = Str(e, "callbackName");
				const bool hasID = Num(e, "sliderID", id);
				if (!Taken(static_cast<int>(typeD), cb, hasID, id)) {
					continue;
				}
				const auto k = names.Next(Str(e, "text"), cb).k;
				shape = Mix(shape, k);
				const auto hit = g_byKey.find(k);
				if (hit == g_byKey.end()) {
					continue;
				}
				g_entries[hit->second].at = i;
				double pos = 0;
				if (Num(e, "position", pos) && Usable(pos)) {
					seen.emplace_back(hit->second, pos);
				} else {
					lost.push_back(hit->second);
				}
			}

			const auto us = Since(t0);
			++g_counts.watches;
			g_counts.watchMax = (std::max)(g_counts.watchMax, us);

			// Over an NPC the list's shape is watched too (RaceMenu fills it after
			// the editor opens), but its positions are the player's (E28, D389):
			// the values are read from the NPC.
			if (EditedActor::IsNpc()) {
				shape = MixTabs(shape, ReadTabs(movie));
			}
			switch (NpcSliders::Decide(EditedActor::IsNpc(), shape, g_shape, g_ready)) {
			case NpcSliders::Look::kCensus:
				Census(fmt::format("{}: the film's list changed", a_why));
				return -1;
			case NpcSliders::Look::kNothing:
				return NpcReread(a_why);
			case NpcSliders::Look::kValues:
				break;
			}
			json values = json::object();
			int  moved = 0;
			for (const auto& [idx, pos] : seen) {
				auto& x = g_entries[idx];
				if (!x.hasValue || std::abs(x.value - pos) > 1e-6) {
					x.value = pos;
					x.hasValue = true;
					values[x.k] = pos;
					++moved;
				}
			}
			for (const auto idx : lost) {
				auto& x = g_entries[idx];
				if (x.hasValue) {
					x.hasValue = false;
					values[x.k] = nullptr;
					++moved;
				}
			}
			if (moved > 0 || a_logQuiet) {
				spdlog::info("[sliders] read back ({}): {} values changed since the page last had them, {} us", a_why,
					moved, us);
			}
			if (moved > 0) {
				Panel::Bridge::Send("slider-values", { { "values", std::move(values) } });
			}
			return moved;
		}

		// The entry under a_key, read from the film now: the index the last read
		// left is tried first, and the whole list only if that entry moved.
		bool Find(RE::GFxValue& a_items, const Entry& a_x, RE::GFxValue& a_out, double& a_id)
		{
			const auto matches = [&](const RE::GFxValue& e) {
				return Str(e, "text") == a_x.text && Str(e, "callbackName") == a_x.cb && Num(e, "sliderID", a_id);
			};
			return FilmRows::Find(a_items.GetArraySize(), a_x.at, a_x.rep, [&](std::uint32_t i) {
				return a_items.GetElement(i, &a_out) && a_out.IsObject() && matches(a_out);
			}) >= 0;
		}

		// RaceMenu's own slider routine, in its order (see the header).
		void WriteNow(const std::string& a_key, double a_value, bool a_final, bool a_back)
		{
			const auto t0 = Clock::now();
			const auto hit = g_byKey.find(a_key);
			if (hit == g_byKey.end()) {
				spdlog::warn("[sliders] set '{}': no such slider on the last list - nothing written", a_key);
				return;
			}
			auto& x = g_entries[hit->second];

			// D389: over an NPC the value goes to its base's face morph, and the
			// head is rebuilt once the hand stops (Edit/Npc); a row of the body
			// goes where its route says (D427).
			if (EditedActor::IsNpc()) {
				if (x.route.to != NpcShape::To::kFace) {
					NpcWrite(x, a_value, a_final, a_back);
					return;
				}
				auto*     npc = EditedActor::Base();
				const int m = Panel::RaceMenuFilm::MorphIndex(x.text);
				if (!npc || !npc->faceData || m < 0) {
					spdlog::warn("[sliders] set '{}' over an NPC: no face data or no morph - nothing written", a_key);
					return;
				}
				const double v = std::clamp(a_value, (std::min)(x.min, x.max), (std::max)(x.min, x.max));
				npc->faceData->morphs[m] = static_cast<float>(v);
				x.value = v;
				x.hasValue = true;
				++g_counts.sets;
				if (a_final) {
					spdlog::info("[sliders] NPC set '{}' morph {} = {} on base {:08X} (final)", x.text, m, v, npc->GetFormID());
					Session::RequestRedraw(true);
					Panel::Bridge::Send("slider-values", { { "values", { { x.k, ValueOf(x) } } } });
				}
				return;
			}

			auto*        movie = Movie();
			RE::GFxValue list, items, e;
			double       id = -1;
			if (!movie || !Entries(movie, "itemList", list, items) || !Find(items, x, e, id)) {
				spdlog::warn("[sliders] set '{}': the entry is no longer on the film - nothing written", a_key);
				return;
			}

			double v = std::clamp(a_value, (std::min)(x.min, x.max), (std::max)(x.min, x.max));
			if (std::strcmp(x.kind, "skee-whole") == 0) {
				v = std::round(v);
			}

			bool         called = false;
			RE::GFxValue gd;
			if (movie->GetVariable(&gd, "_global.gfx.io.GameDelegate") && !gd.IsUndefined() && !gd.IsNull()) {
				RE::GFxValue name, params;
				movie->CreateString(&name, x.cb.c_str());
				movie->CreateArray(&params);
				params.PushBack(RE::GFxValue(v));
				params.PushBack(RE::GFxValue(id));
				const std::array<RE::GFxValue, 2> args{ name, params };
				called = gd.Invoke("call", nullptr, args);
			}
			const bool positioned = e.SetMember("position", RE::GFxValue(v));

			const auto now = Clock::now();
			auto&      sent = g_sent[a_key];
			const int  step = ++sent.second;
			bool       evented = false;
			bool       held = false;
			if (a_final || step == 1 || now - sent.first >= kEventGap) {
				RE::GFxValue skse;
				if (movie->GetVariable(&skse, "_global.skse") && skse.IsObject()) {
					RE::GFxValue ev, cbv;
					movie->CreateString(&ev, "RSM_SliderChange");
					movie->CreateString(&cbv, x.cb.c_str());
					const std::array<RE::GFxValue, 3> args{ ev, cbv, RE::GFxValue(v) };
					evented = skse.Invoke("SendModEvent", nullptr, args);
				}
				sent.first = now;
			} else {
				held = true;
			}
			bool redrawn = false;
			if (a_final) {
				redrawn = list.Invoke("InvalidateData");
			}

			double back = v;
			Num(e, "position", back);
			x.value = back;
			x.hasValue = Usable(back);
			++g_counts.sets;

			if (step == 1 || a_final) {
				spdlog::info("[sliders] set '{}' ({}) {} sliderID {} callback {}: {} -> position {} (GameDelegate.call {}, "
							 "position {}, RSM_SliderChange {}, InvalidateData {}), {} us, value {} of the gesture{}",
					x.text, x.label, x.kind, id, x.cb, a_value, back, called, positioned,
					held ? "held" : (evented ? "true" : "false"), a_final ? (redrawn ? "true" : "false") : "-", Since(t0),
					step, a_final ? " (final)" : "");
			}
			if (a_final) {
				sent.second = 0;
				// What the film holds now, read back: the page marks a row changed
				// where a value arrives.
				Panel::Bridge::Send("slider-values", { { "values", { { x.k, ValueOf(x) } } } });
			}
		}

		void Drain()
		{
			std::vector<Pending> work;
			{
				std::scoped_lock lock(g_lock);
				work.swap(g_pending);
				g_queued = false;
			}
			for (const auto& p : work) {
				WriteNow(p.k, p.value, p.final, p.back);
			}
		}

		void Queue(std::function<void()> a_fn)
		{
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddUITask(std::move(a_fn));
			} else {
				spdlog::warn("[sliders] no task interface - the film is not reached");
			}
		}

		void OnSet(const json& a_data)
		{
			if (!a_data.contains("k") || !a_data["k"].is_string() || !a_data.contains("v") || !a_data["v"].is_number()) {
				spdlog::warn("[sliders] slider-set without a key and a value: {}", a_data.dump());
				return;
			}
			const bool final = a_data.contains("final") && a_data["final"].is_boolean() && a_data["final"].get<bool>();
			const bool back = a_data.contains("back") && a_data["back"].is_boolean() && a_data["back"].get<bool>();
			bool       queue = false;
			{
				std::scoped_lock lock(g_lock);
				Pending          p{ a_data["k"].get<std::string>(), a_data["v"].get<double>(), final, back };
				const bool       npc = EditedActor::IsNpc();
				const auto       last = std::find_if(g_pending.rbegin(), g_pending.rend(), [&](const Pending& a_x) { return a_x.k == p.k; });
				if (last != g_pending.rend() && (!npc || (last == g_pending.rbegin() && !last->final))) {
					p.final = p.final || last->final;
					*last = std::move(p);
				} else {
					g_pending.push_back(std::move(p));
				}
				queue = !g_queued;
				g_queued = true;
			}
			if (queue) {
				Queue(&Drain);
			}
		}

		void OnGet(const json&)
		{
			Queue([]() {
				if (g_ready) {
					Panel::Bridge::Send("sliders", Message());
				} else {
					Census("the page asked");
				}
			});
		}

		void OnDrawn(const json& a_data)
		{
			const auto rows = a_data.value("rows", 0);
			std::string sections;
			if (a_data.contains("sections") && a_data["sections"].is_object()) {
				for (const auto& [k, v] : a_data["sections"].items()) {
					sections += fmt::format("{}{}={}", sections.empty() ? "" : ", ", k, v.dump());
				}
			}
			std::string missing;
			int         notDrawn = 0;
			if (a_data.contains("notDrawn") && a_data["notDrawn"].is_array()) {
				for (const auto& k : a_data["notDrawn"]) {
					++notDrawn;
					if (notDrawn <= 10) {
						missing += fmt::format("{}{}", missing.empty() ? "" : ", ", k.is_string() ? k.get<std::string>() : k.dump());
					}
				}
			}
			spdlog::info("[sliders] page drew {} rows for {} sliders: {}; not drawn {}{}{}", rows,
				a_data.value("sliders", 0), sections, notDrawn, notDrawn ? ": " : "", missing);
		}

		void OnShown()
		{
			g_looked = Clock::now();
			Queue([]() {
				if (Watch("the panel came on screen", true) == 0 && !g_ready) {
					Census("the panel came on screen");
				}
			});
		}

		// A preset or a race change replaced the character behind the film's
		// back. The game's own 18 morphs are put back on their entries first
		// (RaceMenuFilm, queued ahead of this), so what is read is the face.
		// The panel-shown callback that runs right after reads the list.
		void OnReplaced()
		{
			Panel::RaceMenuFilm::Sync();
		}

		void OnTick()
		{
			// Over an NPC too: the watch reads the list's shape there, never its
			// positions (Watch, E28).
			if (!Session::MenuOpen() || !Panel::IsVisible() || g_watching.load()) {
				return;
			}
			const auto now = Clock::now();
			if (now - g_looked < kWatchGap) {
				return;
			}
			g_looked = now;
			g_watching.store(true);
			Queue([]() {
				Watch("watch", false);
				g_watching.store(false);
			});
		}

		void OnOpened()
		{
			Queue([]() {
				g_counts = {};
				g_sent.clear();
				g_from.clear();
				g_reset.Forget();
				g_unknown.clear();
				g_ready = false;
				g_shape = 0;
				Census("the editor opened");
			});
		}

		void OnClosed()
		{
			Queue([]() {
				spdlog::info("[sliders] RaceSex Menu closed: {} sets, {} censuses (max {} us), {} watches (max {} us)",
					g_counts.sets, g_counts.censuses, g_counts.censusMax, g_counts.watches, g_counts.watchMax);
			});
		}

		bool g_installed = false;
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		Session::OnMenuOpened(&OnOpened);
		Session::OnReplaced(&OnReplaced);
		Session::OnPanelShown(&OnShown);
		Session::OnTick(&OnTick);
		Session::OnMenuClosed(&OnClosed);
		Panel::Bridge::On("sliders-get", &OnGet);
		Panel::Bridge::On("slider-set", &OnSet);
		Panel::Bridge::On("sliders-drawn", &OnDrawn);
		g_installed = true;
		spdlog::info("[sliders] installed");
	}
}
