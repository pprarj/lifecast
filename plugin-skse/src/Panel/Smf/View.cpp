// View.cpp
// Lifecast

#include "Panel/Smf/View.h"

#include "Panel/ActorProtocol.h"
#include "Panel/Smf/ActorView.h"
#include "Panel/Smf/Common.h"
#include "Panel/Smf/Control.h"
#include "Panel/Smf/DeadKeys.h"
#include "Panel/Smf/Face.h"
#include "Panel/Smf/Groups.h"
#include "Panel/Smf/History.h"
#include "Panel/Smf/Keys.h"
#include "Panel/Smf/Mouse.h"
#include "Panel/Smf/Presets.h"
#include "Panel/Smf/Skin.h"
#include "Panel/Smf/Theme.h"

#include "Edit/NpcProtocol.h"
#include "Panel/Bridge.h"
#include "Version.h"

#include "SKSEMenuFramework/SKSEMenuFramework.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <vector>

namespace Lifecast::Panel::Smf
{
	namespace
	{
		namespace IG = ImGuiMCP;
		using json = nlohmann::json;
		using Clock = std::chrono::steady_clock;

		// The stage's numbers, the same as stage.js's: degrees per pixel of a
		// drag, degrees per button press, units per button press, and how
		// often a drag is sent.
		constexpr float kTurnPerPx = 0.4f;
		constexpr float kLiftPerPx = 0.3f;
		constexpr float kPanPerPx = 0.3f;
		constexpr float kTiltPerPx = 0.1f;
		constexpr float kTurnStep = 15.0f;
		constexpr float kDistanceStep = 10.0f;
		constexpr float kLiftStep = 10.0f;
		constexpr float kTiltStep = 5.0f;
		constexpr float kNear = 0.01f;
		constexpr auto  kSendEvery = std::chrono::milliseconds(50);

		struct Slider
		{
			std::string k;
			std::string label;
			std::string lower;  // what the row shows, in lower case, for the search
			std::string tab;
			std::string kind;   // "engine" for the game's 18 (sliders.js)
			std::string text;   // the film's own text, by which the 18 are known
			std::string shown;  // the row's name: the short one for the 18 ("Length" under Nose)
			float       min = 0.0f;
			float       max = 1.0f;
			float       step = 0.01f;
			bool        has = false;
			float       v = 0.0f;
			bool        active = false;
			float       before = 0.0f;  // the value when the hand took the slider (History)
			char        typed[24] = {};
			// The first number the row ever received is its baseline, as a
			// row of the page keeps it (controls.js, V079): "changed" is the
			// value now against it.
			bool        hasInitial = false;
			float       initial = 0.0f;
		};

		// One row of "In RaceMenu" (delegate.js): a handover to RaceMenu.
		struct Door
		{
			std::string key;  // what "show-racemenu" carries as "for"
			std::string label;
			std::string note;
		};

		struct Tab
		{
			std::string              id;
			std::string              label;
			std::string              key;
			std::uint32_t            flag = 0;
		};

		// A section the film's sliders go to (sliders.js build): the game's
		// 18 at its head, the others after the look's controls (D325).
		struct Film
		{
			std::string              key;
			std::string              title;
			std::vector<std::size_t> head;
			std::vector<std::size_t> rows;
			bool                     modTab = false;
		};

		// The "stage" message (Stage.cpp State), as stage.js reads it.
		struct StageState
		{
			bool        ready = false;
			bool        npc = false;     // the view goes around an NPC (D442)
			bool        free = false;
			bool        forced = false;  // the comparison holds the free camera on
			bool        lock = true;     // absent is on, as stage.js reads it
			bool        tilt = false;    // the camera has a node to tilt by
			double      turn = 0.0;
			double      distance = 0.0;
			double      lift = 0.0;
			double      pan = 0.0;
			double      tiltDeg = 0.0;
			double      minDistance = 0.0;
			double      maxDistance = 0.0;
			double      liftMin = 0.0;
			double      liftMax = 0.0;
			double      tiltMax = 0.0;
			json        tuning;  // development builds only (LIFECAST_TUNING)
			json        tuningDefaults;
			std::string why;
		};

		// A drag in the stage frame (stage.js pointerdown): what it moves.
		enum class Drag
		{
			kNone,
			kTurn,
			kLift,
			kTilt,
			kCopy,
			kCopyMove
		};

		// The model. Written by Receive, read by Draw; both on the game thread
		// (measured), and held under the lock all the same.
		std::mutex                                g_mx;
		bool                                      g_helloed = false;

		// D389: the editor over an NPC (npc.js on the page).
		struct NpcView
		{
			bool        on = false;
			std::string name;
			std::string ref;
			bool        generic = false;
			bool        sharedFace = false;
			bool        shape = true;  // the face can be reshaped (D392); else shapeWhy says why not
			bool        leaving = false;
			std::string shapeWhy;
			std::string note;
		};
		NpcView           g_npc;
		std::atomic<bool> g_npcOn{ false };
		std::string                               g_dll = "?";
		bool                                      g_compatible = true;
		bool                                      g_visible = false;
		bool                                      g_card = false;
		std::string                               g_cardKey = "F4";
		std::atomic_bool                          g_hybrid = true;  // the default form (D289)
		// The open category (Groups, or kCatAll), or kCatNone: the first open
		// of the game shows no category, as belt.js does (D323); later opens
		// keep the player's, on the section last shown in it (D325).
		constexpr int                             kCatNone = Groups::kNone;
		constexpr int                             kCatAll = Groups::kCount;
		int                                       g_cat = kCatNone;
		std::string                               g_region;
		std::unordered_map<int, std::string>      g_lastRegion;
		bool                                      g_slidersReady = false;
		std::vector<Slider>                       g_sliders;
		std::unordered_map<std::string, std::size_t> g_byKey;
		std::vector<Tab>                          g_tabs;
		std::vector<Film>                         g_film;  // the sections the film's sliders go to
		std::unordered_map<std::string, std::uint32_t> g_mounted;  // section key -> the order it was first seen in
		int                                       g_modTabs = 0;
		bool                                      g_noneArmed = false;  // no mod tab since g_noneSince
		Clock::time_point                         g_noneSince{};
		std::string                               g_signature;
		bool                                      g_needDrawn = false;
		json                                      g_categories = json::array();
		StageState                                g_stage;
		bool                                      g_stageVisible = true;  // "stage-visible"
		Clock::time_point                         g_laltZoomAt{};
		Box                                       g_popup;
		bool                                      g_havePopup = false;
		bool                                      g_inPopup = false;
		std::unordered_map<std::string, float>    g_rowWidth;         // a centred row's width, last frame (RowEnd)
		float                                     g_rowLeft = 0.0f;
		bool                                      g_arrowUsed = false;  // a row took this frame's arrow (ArrowUsed)
		std::uint32_t                             g_received = 0;
		std::uint32_t                             g_ignored = 0;
		std::vector<Door>                         g_doors;            // "In RaceMenu": the fixed rows, then the live ones
		Clock::time_point                         g_helloAskedAt{};   // when the view said hello (the bridge's status)
		int                                       g_cardFrames = 0;   // frames the card has been drawn since it came on
		float                                     g_scaleShown = 1.0f;  // the scale the settings last carried

		// The look is asked when the view comes on screen, as the page asks it
		// when it attaches (look.js). On a new game the view is there before
		// the RaceSex Menu has built its head-part lists, and that first
		// reading comes from the data handler (1.6 E4, cell N); the page only
		// attaches once it has loaded. So the view asks once more when
		// RaceMenu's film arrives built: a "sliders" or "racemenu-categories"
		// with entries that is not the answer to the view's own ask (the
		// first one of each after coming on screen) - the DLL sends those
		// when the film's list changes.
		bool                                      g_lookAfterFilm = false;
		Clock::time_point                         g_shownAt{};
		int                                       g_slidersSinceShown = 0;
		int                                       g_categoriesSinceShown = 0;

		// What the view sends, until a task hands it to the bridge.
		std::mutex               g_outMx;
		std::vector<std::string> g_out;
		std::uint32_t            g_sent = 0;

		// Render-only.
		char              g_search[128] = {};
		bool              g_changedOnly = false;  // the "Changed" filter (search.js)
		std::string       g_beltFor;  // what the belt line last logged
		std::string       g_counterFor = "\x01";  // what the counter line last logged
		Drag              g_drag = Drag::kNone;
		int               g_dragButton = 0;
		bool              g_dragFromGame = false;
		float             g_accTurn = 0.0f;
		float             g_accLift = 0.0f;
		float             g_accPan = 0.0f;
		float             g_accTilt = 0.0f;
		float             g_accCopyTurn = 0.0f;
		float             g_accAcross = 0.0f;
		float             g_accDepth = 0.0f;
		Clock::time_point g_dragSent{};
		std::uint32_t     g_drags = 0;
		std::uint32_t     g_gameDrags = 0;
		std::uint32_t     g_wheels = 0;

		// The game's mouse under the hybrid form (D310), written by the
		// backend's input sink and read once a frame by the stage. Button bits:
		// 1 left, 2 right.
		std::atomic_int g_gmDx = 0;
		std::atomic_int g_gmDy = 0;
		std::atomic_int g_gmDown = 0;
		std::atomic_int g_gmUp = 0;
		std::atomic_int g_gmWheel = 0;  // notches, up positive
		std::atomic_bool g_gmOver = false;  // the game's cursor is on one of the view's windows
		StagePress       g_press;
		Clock::time_point g_sliderSent{};
		// RaceMenu's zoom is a toggle the DLL asks for (Stage.cpp OnZoom) and
		// cannot read back, so the view keeps no guess of it: one neutral label,
		// and the wheel toggles whatever its direction (D290).
		std::uint32_t     g_zooms = 0;
		Clock::time_point g_wheelZoomAt{};
		bool              g_scaleHeard = false;
		float             g_frameLeft = -1.0f;
		float             g_frameRight = -1.0f;

		// Where the widgets were last frame, screen pixels, for the state
		// line: a test bench clicks by it.
		std::vector<std::string> g_layout;
		std::string              g_lastLayout;
		int                      g_layoutSoon = 0;  // frames left before the layout is logged
		float                    g_clipBottom = 0.0f;

		using Common::Lower;
		using Common::Rect;
		using Common::Send;

		std::string Hex(const char* a_s)
		{
			std::string out;
			for (const unsigned char* p = reinterpret_cast<const unsigned char*>(a_s); *p; ++p) {
				out += fmt::format("{}{:02X}", out.empty() ? "" : " ", *p);
			}
			return out;
		}

		float Num(const json& a_o, const char* a_key, float a_fallback)
		{
			const auto it = a_o.find(a_key);
			return it != a_o.end() && it->is_number() ? it->get<float>() : a_fallback;
		}

		void SetValue(Slider& a_s, const json& a_v)
		{
			if (a_s.active) {
				return;
			}
			a_s.has = a_v.is_number();
			if (a_s.has) {
				a_s.v = a_v.get<float>();
				if (!a_s.hasInitial) {
					a_s.hasInitial = true;
					a_s.initial = a_s.v;
				}
			}
		}

		bool Changed(const Slider& a_s)
		{
			return a_s.has && a_s.hasInitial && std::abs(a_s.v - a_s.initial) > 1e-6f;
		}

		// controls.js mountedAt: the order a section key was first seen in. A
		// section is never unmounted (sliders.js), so the order holds for the
		// run of the game; it breaks ties inside "morph:*" and "face:*".
		std::uint32_t Mount(const std::string& a_key)
		{
			return g_mounted.try_emplace(a_key, static_cast<std::uint32_t>(g_mounted.size())).first->second;
		}

		// sliders.js titleOf: an all-caps tab label in title case.
		std::string TitleOf(const std::string& a_label)
		{
			if (a_label.empty()) {
				return "Sliders";
			}
			for (const unsigned char c : a_label) {
				if (std::toupper(c) != c) {
					return a_label;
				}
			}
			std::string out;
			bool        start = true;
			for (const unsigned char c : a_label) {
				if (std::isspace(c)) {
					out += static_cast<char>(c);
					start = true;
					continue;
				}
				out += static_cast<char>(start ? std::toupper(c) : std::tolower(c));
				start = false;
			}
			return out;
		}

		// sliders.js ENGINE: the game's 18, by the text RaceMenu gives them:
		// face section and row name. The order is the order of the rows.
		struct Engine
		{
			const char* text;
			const char* part;
			const char* name;
		};
		constexpr Engine kEngine[] = {
			{ "Nose Length", "Nose", "Length" }, { "Nose Height", "Nose", "Height" },
			{ "Jaw Height", "Jaw", "Height" }, { "Jaw Width", "Jaw", "Width" }, { "Jaw Forward", "Jaw", "Forward" },
			{ "Cheekbone Height", "Cheekbones", "Height" }, { "Cheekbone Width", "Cheekbones", "Width" },
			{ "Eye Height", "Eyes", "Height" }, { "Eye Width", "Eyes", "Width" }, { "Eye Depth", "Eyes", "Depth" },
			{ "Brow Height", "Brows", "Height" }, { "Brow Width", "Brows", "Width" }, { "Brow Forward", "Brows", "Forward" },
			{ "Mouth Height", "Mouth", "Height" }, { "Mouth Forward", "Mouth", "Forward" },
			{ "Chin Width", "Chin", "Width" }, { "Chin Length", "Chin", "Length" }, { "Chin Forward", "Chin", "Forward" },
		};
		constexpr int kNoEngine = 1 << 20;

		// The Russian game labels the same 18 in Russian (sliders.js RU),
		// as UTF-8: the same rows, by alias.
		struct Alias
		{
			const char* text;
			const char* english;
		};
		constexpr Alias kEngineRu[] = {
			{ "\xD0\x94\xD0\xBB\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD0\xBD\xD0\xBE\xD1\x81\xD0\xB0", "Nose Length" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD0\xBD\xD0\xBE\xD1\x81\xD0\xB0", "Nose Height" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD1\x87\xD0\xB5\xD0\xBB\xD1\x8E\xD1\x81\xD1\x82\xD0\xB8", "Jaw Height" },
			{ "\xD0\xA8\xD0\xB8\xD1\x80\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD1\x87\xD0\xB5\xD0\xBB\xD1\x8E\xD1\x81\xD1\x82\xD0\xB8", "Jaw Width" },
			{ "\xD0\xA7\xD0\xB5\xD0\xBB\xD1\x8E\xD1\x81\xD1\x82\xD1\x8C\x20\xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB4", "Jaw Forward" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD1\x81\xD0\xBA\xD1\x83\xD0\xBB", "Cheekbone Height" },
			{ "\xD0\xA8\xD0\xB8\xD1\x80\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD1\x81\xD0\xBA\xD1\x83\xD0\xBB", "Cheekbone Width" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD0\xB3\xD0\xBB\xD0\xB0\xD0\xB7", "Eye Height" },
			{ "\xD0\xA0\xD0\xB0\xD1\x81\xD1\x81\xD1\x82\xD0\xBE\xD1\x8F\xD0\xBD\xD0\xB8\xD0\xB5\x20\xD0\xBC\xD0\xB5\xD0\xB6\xD0\xB4\xD1\x83\x20\xD0\xB3\xD0\xBB\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xBC\xD0\xB8", "Eye Width" },
			{ "\xD0\x93\xD0\xBB\xD1\x83\xD0\xB1\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD0\xB3\xD0\xBB\xD0\xB0\xD0\xB7\xD0\xBD\xD0\xB8\xD1\x86", "Eye Depth" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD0\xB1\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB5\xD0\xB9", "Brow Height" },
			{ "\xD0\xA8\xD0\xB8\xD1\x80\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD0\xB1\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB5\xD0\xB9", "Brow Width" },
			{ "\xD0\x91\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB8\x20\xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB4", "Brow Forward" },
			{ "\xD0\x92\xD1\x8B\xD1\x81\xD0\xBE\xD1\x82\xD0\xB0\x20\xD0\xB3\xD1\x83\xD0\xB1", "Mouth Height" },
			{ "\xD0\x93\xD1\x83\xD0\xB1\xD1\x8B\x20\xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB4", "Mouth Forward" },
			{ "\xD0\xA8\xD0\xB8\xD1\x80\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD0\xBF\xD0\xBE\xD0\xB4\xD0\xB1\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xB0", "Chin Width" },
			{ "\xD0\x94\xD0\xBB\xD0\xB8\xD0\xBD\xD0\xB0\x20\xD0\xBF\xD0\xBE\xD0\xB4\xD0\xB1\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xB0", "Chin Length" },
			{ "\xD0\x9F\xD0\xBE\xD0\xB4\xD0\xB1\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB4\xD0\xBE\xD0\xBA\x20\xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB4", "Chin Forward" },
		};

		// The tab sliders.js gives its own section: the body scales.
		constexpr const char* kScales = "rsm_body_scale";

		int EngineAt(const Slider& a_s)
		{
			if (a_s.kind != "engine") {
				return kNoEngine;
			}
			std::string_view text = a_s.text;
			for (const auto& a : kEngineRu) {
				if (text == a.text) {
					text = a.english;
					break;
				}
			}
			for (int i = 0; i < static_cast<int>(std::size(kEngine)); ++i) {
				if (text == kEngine[i].text) {
					return i;
				}
			}
			return kNoEngine;
		}

		// sliders.js homeOf, for a slider that is not one of the 18: the
		// section key and its title (empty: a section that has its own).
		std::pair<std::string, std::string> HomeOf(const Slider& a_s)
		{
			const Tab* tab = nullptr;
			for (const auto& t : g_tabs) {
				if (t.id == a_s.tab) {
					tab = &t;
					break;
				}
			}
			if (!tab) {
				return { "morph:-", "Other Sliders" };
			}
			if (!tab->key.empty()) {
				return tab->key == kScales ? std::pair<std::string, std::string>{ "scales", "Body Scales" } :
				                             std::pair<std::string, std::string>{ "morph:" + tab->key, tab->label };
			}
			// RaceMenu's Body tab (bit 4) has a section of its own (D283).
			if (tab->flag == 4) {
				return { "body:sliders", "Body Sliders" };
			}
			// RaceMenu's tabs by bit that have a section here already.
			switch (tab->flag) {
			case 32:
				return { "face:Eyes", "" };
			case 64:
				return { "face:Brows", "" };
			case 128:
				return { "face:Mouth", "" };
			case 256:
				return { "look:Hair", "" };
			default:
				return { "face:tab:" + tab->id, TitleOf(tab->label) };
			}
		}

		const Film* FilmOf(std::string_view a_key)
		{
			for (const auto& f : g_film) {
				if (f.key == a_key) {
					return &f;
				}
			}
			return nullptr;
		}

		int FilmRows(const Film* a_f)
		{
			return a_f ? static_cast<int>(a_f->head.size() + a_f->rows.size()) : 0;
		}

		// sliders.js build(): every slider to the section homeOf gives it, the
		// game's 18 at the head of their face part in the table's order, the
		// rest in the film's. The sections stay; only their rows are rebuilt.
		void PlaceSliders()
		{
			auto film = [](const std::string& a_key, const std::string& a_title) -> Film& {
				Mount(a_key);
				for (auto& f : g_film) {
					if (f.key == a_key) {
						if (!a_title.empty()) {
							f.title = a_title;
						}
						return f;
					}
				}
				g_film.push_back({ a_key, a_title, {}, {}, false });
				return g_film.back();
			};
			for (auto& f : g_film) {
				f.head.clear();
				f.rows.clear();
				f.modTab = false;
			}
			// A mod's tab is a section even when it holds nothing.
			g_modTabs = 0;
			for (const auto& t : g_tabs) {
				if (!t.key.empty() && t.key != kScales) {
					++g_modTabs;
					film("morph:" + t.key, t.label).modTab = true;
				}
			}
			std::vector<std::pair<int, std::size_t>> order;
			for (std::size_t i = 0; i < g_sliders.size(); ++i) {
				order.emplace_back(EngineAt(g_sliders[i]), i);
			}
			std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			for (const auto& [e, i] : order) {
				auto& s = g_sliders[i];
				if (e != kNoEngine) {
					s.shown = kEngine[e].name;
					film(std::string("face:") + kEngine[e].part, kEngine[e].part).head.push_back(i);
				} else {
					s.shown = s.label;
					const auto [key, title] = HomeOf(s);
					film(key, title).rows.push_back(i);
				}
				s.lower = Lower(s.shown);
			}
			// sliders.js: the six seconds start at the first list with no mod
			// tab, and a mod tab ends them.
			if (g_modTabs > 0) {
				g_noneArmed = false;
			} else if (!g_noneArmed) {
				g_noneArmed = true;
				g_noneSince = Clock::now();
			}
		}

		void OnSliders(const json& a_data)
		{
			if (!a_data.value("ready", false) || !a_data.contains("tabs") || !a_data["tabs"].is_array() ||
				!a_data.contains("sliders") || !a_data["sliders"].is_array()) {
				return;
			}
			const auto& tabs = a_data["tabs"];
			const auto& sliders = a_data["sliders"];

			std::string sig;
			for (const auto& t : tabs) {
				sig += t.value("id", std::string()) + "\x1f" + t.value("label", std::string()) + "\x1e";
			}
			for (const auto& s : sliders) {
				sig += fmt::format("{}\x1f{}\x1f{}\x1f{}\x1f{}\x1f{}\x1e", s.value("k", std::string()),
					s.value("label", std::string()), s.value("tab", std::string()), Num(s, "min", 0.0f), Num(s, "max", 1.0f),
					Num(s, "step", 0.01f));
			}
			g_slidersReady = true;
			if (sig == g_signature) {
				for (const auto& s : sliders) {
					const auto it = g_byKey.find(s.value("k", std::string()));
					if (it != g_byKey.end() && s.contains("value")) {
						SetValue(g_sliders[it->second], s["value"]);
					}
				}
				return;
			}
			const bool same = !g_signature.empty();
			g_signature = std::move(sig);

			// A rebuilt list keeps each row's baseline: it is the first number
			// the row ever received, and a new list of the same sliders is not
			// a new first number. Another character's list is (npc-state).
			std::unordered_map<std::string, float> baselines;
			for (const auto& s : g_sliders) {
				if (same && s.hasInitial) {
					baselines[s.k] = s.initial;
				}
			}

			g_tabs.clear();
			for (const auto& t : tabs) {
				Tab tab;
				tab.id = t.value("id", std::string());
				tab.label = t.value("label", tab.id);
				tab.key = t.value("key", std::string());
				tab.flag = t.value("flag", 0u);
				if (!tab.id.empty()) {
					g_tabs.push_back(std::move(tab));
				}
			}
			g_sliders.clear();
			g_byKey.clear();
			for (const auto& s : sliders) {
				Slider row;
				row.k = s.value("k", std::string());
				row.label = s.value("label", s.value("text", row.k));
				row.tab = s.value("tab", std::string());
				row.kind = s.value("kind", std::string());
				row.text = s.value("text", std::string());
				row.min = Num(s, "min", 0.0f);
				row.max = Num(s, "max", 1.0f);
				// The game's 18 move by a hundredth, as the page's (sliders.js
				// makeRow): RaceMenu's own tenth made a press 0.5 (1.8.0 E23).
				row.step = row.kind == "engine" ? 0.01f : Num(s, "step", 0.01f);
				if (row.max <= row.min) {
					row.max = row.min + 1.0f;
				}
				if (const auto b = baselines.find(row.k); b != baselines.end()) {
					row.hasInitial = true;
					row.initial = b->second;
				}
				if (s.contains("value")) {
					SetValue(row, s["value"]);
				}
				if (row.k.empty()) {
					continue;
				}
				g_byKey[row.k] = g_sliders.size();
				g_sliders.push_back(std::move(row));
			}
			PlaceSliders();
			g_needDrawn = true;
			std::string where;
			for (const auto& f : g_film) {
				if (const int n = FilmRows(&f); n > 0) {
					where += fmt::format("{}{} {}", where.empty() ? "" : ", ", f.key, n);
				}
			}
			spdlog::info("[smf] view: {} sliders from {} tabs, by section: {}", g_sliders.size(), g_tabs.size(), where);
		}

		// "In RaceMenu" (delegate.js): the fixed rows (D027), then a door for
		// every live category this build does not cover. Matched by label and
		// never by flag, as the page does (D082): a label that moves becomes a
		// door, never a duplicate. A keyed category has a tab of its own in
		// Sliders, so it gets no door.
		constexpr const char* kCovered[] = { "$ALL", "RACE", "BODY", "HEAD", "FACE", "EYES", "BROW", "MOUTH", "HAIR", "$EXTRA",
			"$EXPRESSIONS", "$COLORS", "$MAKEUP", "$BODY PAINT", "$HAND PAINT", "$FOOT PAINT", "$FACE PAINT", "$BODY SCALES" };

		void BuildDoors()
		{
			std::vector<Door> doors{ { "sculpt", "Sculpt", "Free-form editing of the head mesh." } };
			for (const auto& e : g_categories) {
				if (!e.is_object()) {
					continue;
				}
				const auto text = e.value("text", std::string());
				const auto key = e.value("key", std::string());
				if (text.empty() || !key.empty() ||
					std::find(std::begin(kCovered), std::end(kCovered), text) != std::end(kCovered)) {
					continue;
				}
				doors.push_back({ "category:" + text, text, "RaceMenu has this tab; the Lifecast does not build it." });
			}
			std::string list;
			for (const auto& d : doors) {
				list += (list.empty() ? "" : ", ") + d.key;
			}
			std::string before;
			for (const auto& d : g_doors) {
				before += (before.empty() ? "" : ", ") + d.key;
			}
			g_doors = std::move(doors);
			if (list != before) {
				spdlog::info("[smf] view: in-racemenu {} door(s) from {} categories: {}", g_doors.size(), g_categories.size(),
					list);
				Common::LayoutSoon();
			}
		}

		// stage.js: LAlt swaps far and near in standard, at most once in 400 ms.
		// Two sources in the view (D318): the game's input while the hybrid
		// owner is the game (SmfBackend's sink, as "key-lalt"), and ImGui while
		// the window holds the input. A press both hear is one swap.
		void LeftAlt(const char* a_from)
		{
			const auto now = Clock::now();
			const char* what = "ignored (the stage is not ready)";
			if (g_stage.ready && g_stage.free && !g_stage.npc) {
				what = "ignored (free mode)";
			} else if (g_stage.ready && now - g_laltZoomAt < std::chrono::milliseconds(400)) {
				what = "ignored (within 400 ms of the last)";
			} else if (g_stage.ready) {
				g_laltZoomAt = now;
				Send("stage-zoom", { { "from", "dll-lalt" } });
				++g_zooms;
				what = "stage-zoom";
			}
			spdlog::info("[smf] view: LAlt from {} - {}", a_from, what);
		}

		void SendDrawn()
		{
			g_needDrawn = false;
			json        sections = json::object();
			std::size_t rows = 0;
			for (const auto& f : g_film) {
				if (const int n = FilmRows(&f); n > 0) {
					sections[f.key] = n;
					rows += static_cast<std::size_t>(n);
				}
			}
			Send("sliders-drawn",
				{ { "rows", rows }, { "sliders", g_sliders.size() }, { "sections", std::move(sections) },
					{ "notDrawn", json::array() } });
		}

		void AskAll()
		{
			Send("settings-get");
			Send("actor-key-get");
			if constexpr (Edit::NpcProtocol::kInThisDll) {
				Send("npc-key-get");
			}
			Send("racemenu-categories-get");
			Send("sliders-get");
			Send("stage-get");
			Send("npc-get");
			Control::Ask();
			Face::Ask();
			Skin::Ask();
			g_lookAfterFilm = false;
			g_shownAt = Clock::now();
			g_slidersSinceShown = 0;
			g_categoriesSinceShown = 0;
			// the belt's line is logged on every open of the view
			g_beltFor.clear();
		}

		void AskLookAfterFilm(const char* a_what, std::size_t a_n)
		{
			if (g_lookAfterFilm || a_n == 0) {
				return;
			}
			g_lookAfterFilm = true;
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_shownAt).count();
			spdlog::info("[smf] view: RaceMenu's film arrived built ({} {}, {} ms after the view asked) - asking the look again",
				a_n, a_what, ms);
			Send("look-get");
		}

		// The card for the way back (card.js): text only, no input - the window
		// takes none (NoInputs) and the backend gives the input up while the
		// card is on (Panel::ShowCard), so the keyboard and the mouse stay with
		// RaceMenu. It answers "card-state" with what it drew, as the page does
		// from its DOM, on the second frame (the first has no size yet).
		void DrawCard(IG::ImGuiIO* a_io, bool a_holds)
		{
			const Theme::Scope theme(Theme::Kind::kCard);
			IG::SetNextWindowPos(IG::ImVec2{ a_io->DisplaySize.x * 0.5f, Theme::Px(24.0f) }, IG::ImGuiCond_Always,
				IG::ImVec2{ 0.5f, 0.0f });
			IG::Begin("##lifecast-card", nullptr,
				IG::ImGuiWindowFlags_NoDecoration | IG::ImGuiWindowFlags_NoInputs | IG::ImGuiWindowFlags_AlwaysAutoResize |
					IG::ImGuiWindowFlags_NoSavedSettings | IG::ImGuiWindowFlags_NoFocusOnAppearing);
			Theme::Body();
			Theme::LogWindow(Theme::Kind::kCard);
			IG::TextUnformatted("Press");
			IG::SameLine();
			IG::TextColored(Theme::Color::Accent(), "%s", g_cardKey.c_str());
			IG::SameLine();
			IG::TextUnformatted("to return to Lifecast");
			if (++g_cardFrames == 2) {
				const auto pos = IG::GetWindowPos();
				const auto size = IG::GetWindowSize();
				const auto text = fmt::format("Press {} to return to Lifecast", g_cardKey);
				Send("card-state", { { "on", true }, { "from", "smf-view" }, { "text", text }, { "holds", a_holds },
									   { "rect", { std::lround(pos.x), std::lround(pos.y), std::lround(size.x), std::lround(size.y) } },
									   { "viewport", { std::lround(a_io->DisplaySize.x), std::lround(a_io->DisplaySize.y) } } });
				spdlog::info("[smf] view: card drawn at {:.0f},{:.0f} {:.0f}x{:.0f} '{}' - the window holds the input: {}", pos.x,
					pos.y, size.x, size.y, text, a_holds);
			}
			IG::End();
		}

		// One button of the stage bar; disabled when a_off (at its limit, or
		// held by the comparison). True when clicked.
		bool StageButton(const char* a_label, const char* a_rect, bool a_off, const char* a_tip)
		{
			IG::BeginDisabled(a_off);
			const bool clicked = IG::Button(a_label);
			Rect(a_rect);
			IG::SetItemTooltip("%s", a_tip);
			IG::EndDisabled();
			return clicked;
		}

		void Bar()
		{
			IG::SameLine();
			IG::TextDisabled("|");
			IG::SameLine();
		}

		// The tuning knobs, only when a development DLL sends "tuning"
		// (stage.js renderTuning): one field per number, sent when it is left.
		// D389: who is edited, the notice for a generic NPC, Cancel and Finish.
		void NpcLeave(const char* a_type)
		{
			if (g_npc.leaving) {
				return;
			}
			g_npc.leaving = true;
			spdlog::info("[smf] view: {}", a_type);
			Send(a_type);
		}

		void DrawNpcBar()
		{
			IG::AlignTextToFramePadding();
			IG::Text("Editing %s (%s)", g_npc.name.empty() ? "a character" : g_npc.name.c_str(), g_npc.ref.c_str());
			if (g_npc.generic || g_npc.sharedFace || !g_npc.note.empty()) {
				std::string tip;
				if (g_npc.generic) {
					tip += "This is a generic character: there are others like it, and your changes are lost when it respawns. ";
				}
				if (g_npc.sharedFace) {
					tip += "This character takes its face from another one. Only this character is changed. ";
				}
				tip += g_npc.note;
				IG::SameLine();
				IG::TextColored(Theme::Color::Bad(), "(!)");
				IG::SetItemTooltip("%s", tip.c_str());
			}
			IG::SameLine();
			if (g_npc.leaving) {
				IG::BeginDisabled(true);
			}
			if (IG::Button("Cancel##npc")) {
				NpcLeave("npc-cancel");
			}
			Rect("npc-cancel");
			IG::SameLine();
			if (IG::Button("Finish##npc")) {
				NpcLeave("npc-finish");
			}
			Rect("npc-finish");
			if (g_npc.leaving) {
				IG::EndDisabled();
			}
			if (!g_npc.shape) {
				IG::TextColored(Theme::Color::Bad(), "%s", g_npc.shapeWhy.c_str());
			}
		}

		void DrawTuning()
		{
			if (!g_stage.tuning.is_object()) {
				return;
			}
			IG::AlignTextToFramePadding();
			IG::TextDisabled("Tuning");
			for (const auto& [k, v] : g_stage.tuning.items()) {
				if (!v.is_number()) {
					continue;
				}
				IG::SameLine();
				IG::SetNextItemWidth(Theme::Px(64.0f));
				float f = v.get<float>();
				const std::string id = k + "##tune";
				IG::InputFloat(id.c_str(), &f, 0.0f, 0.0f, "%.1f");
				if (IG::IsItemDeactivatedAfterEdit() && std::isfinite(f)) {
					Send("stage-tune", { { k, f } });
				}
			}
			IG::SameLine();
			if (IG::Button("Reset all##tune") && g_stage.tuningDefaults.is_object()) {
				Send("stage-tune", g_stage.tuningDefaults);
			}
		}

		// The bar over the stage (stage.js, control.js): Character Control on
		// the first row (D130), the camera on the second, with undo and redo.
		void DrawStage()
		{
			// Every row centred in the bar, as the page's (1.8.0 E23).
			using Common::RowBegin;
			using Common::RowEnd;
			Control::Draw(g_frameLeft, g_frameRight);
			if (!g_stage.ready) {
				// D404: over an NPC the line saying so is not drawn; undo and redo
				// stay. The camera row comes once the view is on the NPC (D442).
				if (!Common::NpcMode()) {
					RowBegin("unavailable");
					IG::TextDisabled("Character view unavailable%s%s", g_stage.why.empty() ? "" : ": ", g_stage.why.c_str());
					RowEnd("unavailable");
				}
				RowBegin("history");
				History::DrawButtons();
				RowEnd("history");
				return;
			}
			const auto& s = g_stage;
			RowBegin("camera");
			IG::AlignTextToFramePadding();
			IG::TextDisabled("Turn");
			IG::SameLine();
			if (StageButton("<##turn-left", "turn-left", false, "Turn left")) {
				Send("stage-move", { { "turn", -kTurnStep } });
			}
			IG::SameLine();
			if (StageButton(">##turn-right", "turn-right", false, "Turn right")) {
				Send("stage-move", { { "turn", kTurnStep } });
			}
			Bar();
			IG::TextDisabled("Camera");
			IG::SameLine();
			// Over an NPC (D442) the same row without the free camera, the lock
			// and the tilt, and with the swap between the face and the body.
			const std::string mode =
				std::string("Free camera: ") + (s.free ? "on" : "off") + (s.forced ? " (comparison)" : "") + "##mode";
			const auto zoomButton = [](const char* a_tip) {
				if (StageButton("Zoom##stage", "zoom", false, a_tip)) {
					Send("stage-zoom", { { "from", "button" } });
					++g_zooms;
				}
			};
			if (s.npc) {
				zoomButton("The face or the whole body (LAlt)");
			} else if (StageButton(mode.c_str(), "mode", s.forced, "Standard is RaceMenu's two positions; free is every move")) {
				Send("stage-mode", { { "free", !s.free } });
			}
			if (s.free) {
				if (!s.npc) {
					IG::SameLine();
					const std::string lock = std::string("Lock on character: ") + (s.lock ? "on" : "off") + "##lock";
					if (StageButton(lock.c_str(), "lock", s.forced,
							"On, the camera keeps the character framed as she moves; off, it stays where you put it")) {
						Send("stage-lock", { { "on", !s.lock } });
					}
				}
				Bar();
				IG::TextDisabled("Zoom");
				IG::SameLine();
				if (StageButton("+##closer", "closer", s.distance <= s.minDistance + kNear, "Closer")) {
					Send("stage-move", { { "distance", -kDistanceStep } });
				}
				IG::SameLine();
				if (StageButton("-##farther", "farther", s.distance >= s.maxDistance - kNear, "Farther")) {
					Send("stage-move", { { "distance", kDistanceStep } });
				}
				Bar();
				IG::TextDisabled("Height");
				IG::SameLine();
				if (StageButton("Up##lift-up", "lift-up", s.lift >= s.liftMax - kNear, "Camera up")) {
					Send("stage-move", { { "lift", kLiftStep } });
				}
				IG::SameLine();
				if (StageButton("Down##lift-down", "lift-down", s.lift <= s.liftMin + kNear, "Camera down")) {
					Send("stage-move", { { "lift", -kLiftStep } });
				}
				if (s.tilt) {
					Bar();
					IG::TextDisabled("Tilt");
					IG::SameLine();
					if (StageButton("Up##tilt-up", "tilt-up", s.lock || s.tiltDeg >= s.tiltMax - kNear, "Tilt one way")) {
						Send("stage-move", { { "tilt", kTiltStep } });
					}
					IG::SameLine();
					if (StageButton("Down##tilt-down", "tilt-down", s.lock || s.tiltDeg <= -s.tiltMax + kNear,
							"Tilt the other way")) {
						Send("stage-move", { { "tilt", -kTiltStep } });
					}
				}
				IG::SameLine();
				if (StageButton("Reframe##stage", "reset", false, "Back to the view the menu opened with")) {
					g_accTurn = g_accLift = g_accPan = g_accTilt = 0.0f;
					Send("stage-reset");
				}
			} else {
				IG::SameLine();
				zoomButton("RaceMenu's own zoom, far and near (LAlt)");
			}
			RowEnd("camera");
			RowBegin("readout");
			IG::AlignTextToFramePadding();
			if (s.npc) {
				IG::TextDisabled("turn %.0f deg  |  distance %.0f  |  height %.0f", s.turn, s.distance, s.lift);
			} else if (s.free) {
				const std::string tilt = s.tilt ? fmt::format("  |  tilt {:.0f} deg", s.tiltDeg) : std::string();
				IG::TextDisabled("turn %.0f deg  |  distance %.0f  |  height %.0f  |  pan %.0f%s", s.turn, s.distance, s.lift,
					s.pan, tilt.c_str());
			} else {
				IG::TextDisabled("turn %.0f deg  |  RaceMenu camera", s.turn);
			}
			Rect("readout");
			// Undo and redo (D130: on this bar, away from Finish on the belt; D303)
			Bar();
			History::DrawButtons();
			DrawTuning();
			RowEnd("readout");
		}

		// Puts a slider back from the history: its value here, and the same
		// final "slider-set" the row sends at the end of a drag.
		void ApplySlider(const std::string& a_k, const json& a_v)
		{
			if (!a_v.is_number()) {
				return;
			}
			const float v = a_v.get<float>();
			if (const auto it = g_byKey.find(a_k); it != g_byKey.end()) {
				auto& s = g_sliders[it->second];
				s.v = v;
				s.has = true;
				s.active = false;
			}
			Send("slider-set", { { "k", a_k }, { "v", v }, { "final", true }, { "back", true } });
		}

		void RecordSlider(const Slider& a_s, float a_before, float a_after)
		{
			const auto k = a_s.k;
			History::Record(a_s.label, a_before, a_after, [k](const json& a_v) { ApplySlider(k, a_v); });
		}

		// A value held to the range and rounded to the row's step, as the
		// page's input does for a drag, a press and a typed number (1.8.0 E23).
		float Snap(const Slider& a_s, float a_v)
		{
			float v = a_v;
			if (a_s.step > 0.0f) {
				v = std::round(v / a_s.step) * a_s.step;
			}
			return (std::clamp)(v, a_s.min, a_s.max);
		}

		// One press of the row's < or > (1.8.0 E17), as the page's stepBy
		// (controls.js) with the page's press size (sliders.js): five steps on
		// a row of more than ten, one step on a shorter one. Rounded to the
		// step, held to the range, sent once as final, one history entry.
		void StepRow(Slider& a_s, int a_dir)
		{
			if (a_s.step <= 0.0f || a_s.active) {
				return;
			}
			const float steps = (a_s.max - a_s.min) / a_s.step;
			const float press = steps > 10.0f ? a_s.step * 5.0f : a_s.step;
			const float v = Snap(a_s, a_s.v + static_cast<float>(a_dir) * press);
			if (v == a_s.v) {
				return;
			}
			const float was = a_s.v;
			a_s.v = v;
			Send("slider-set", { { "k", a_s.k }, { "v", a_s.v }, { "final", true } });
			RecordSlider(a_s, was, a_s.v);
		}

		// Over an NPC whose face can not be reshaped, the game's face sliders are
		// greyed; the body's are not (D427).
		void DrawRow(Slider& a_s)
		{
			const Common::Greyed greyed(a_s.kind == "engine" && Common::ShapeLocked());
			IG::PushID(a_s.k.c_str());
			IG::TextUnformatted(a_s.shown.c_str());
			if (!a_s.has) {
				IG::SameLine();
				IG::TextDisabled("(no value)");
				IG::PopID();
				return;
			}
			const char* format = a_s.step >= 1.0f ? "%.0f" : "%.2f";
			// < slider > typed, as the page's row (controls.js). The > and its
			// spacing come out of the slider's width, beside the typed box's.
			const float arrow = IG::GetFrameHeight() + IG::GetStyle()->ItemSpacing.x;
			if (IG::ArrowButton("##down", IG::ImGuiDir_Left)) {
				StepRow(a_s, -1);
			}
			Rect("down:" + a_s.k);
			IG::SameLine();
			IG::SetNextItemWidth(-(Theme::Px(70.0f) + arrow));
			float       v = a_s.v;
			const float was = a_s.v;
			if (IG::SliderFloat("##v", &v, a_s.min, a_s.max, format)) {
				a_s.v = Snap(a_s, v);
				a_s.active = true;
				const auto now = Clock::now();
				if (now - g_sliderSent >= kSendEvery) {
					g_sliderSent = now;
					Send("slider-set", { { "k", a_s.k }, { "v", a_s.v }, { "final", false } });
				}
			}
			Rect("s:" + a_s.k);
			// The arrow keys over the slider under the mouse are its < and >
			// (1.8.0 E17): read in this view's own window only, never while a
			// field takes typing. SMF's keyboard navigation is a setting of
			// the context every SMF window shares, so it is not switched on.
			const bool hovered = IG::IsItemHovered();
			if (IG::IsItemActivated()) {
				a_s.before = was;
			}
			if (IG::IsItemDeactivatedAfterEdit()) {
				a_s.active = false;
				Send("slider-set", { { "k", a_s.k }, { "v", a_s.v }, { "final", true } });
				RecordSlider(a_s, a_s.before, a_s.v);
			} else if (!IG::IsItemActive()) {
				a_s.active = false;
			}
			if (hovered && !a_s.active) {
				const auto* io = IG::GetIO();
				if (io && !io->WantTextInput && !io->KeyCtrl && !io->KeyAlt) {
					if (IG::IsKeyPressed(IG::ImGuiKey_LeftArrow)) {
						g_arrowUsed = true;
						StepRow(a_s, -1);
						spdlog::info("[smf] key left over {} -> {}", a_s.k, a_s.v);
					} else if (IG::IsKeyPressed(IG::ImGuiKey_RightArrow)) {
						g_arrowUsed = true;
						StepRow(a_s, 1);
						spdlog::info("[smf] key right over {} -> {}", a_s.k, a_s.v);
					}
				}
			}
			IG::SameLine();
			if (IG::ArrowButton("##up", IG::ImGuiDir_Right)) {
				StepRow(a_s, 1);
			}
			Rect("up:" + a_s.k);
			IG::SameLine();
			IG::SetNextItemWidth(Theme::Px(62.0f));
			if (IG::InputTextWithHint("##typed", "type", a_s.typed, sizeof(a_s.typed),
					IG::ImGuiInputTextFlags_CharsDecimal | IG::ImGuiInputTextFlags_EnterReturnsTrue |
						IG::ImGuiInputTextFlags_AutoSelectAll | IG::ImGuiInputTextFlags_CallbackCharFilter,
					&DeadKeys::Filter)) {
				char*       end = nullptr;
				const float t = std::strtof(a_s.typed, &end);
				if (end && end != a_s.typed) {
					const float typedWas = a_s.v;
					a_s.v = Snap(a_s, t);
					RecordSlider(a_s, typedWas, a_s.v);
					spdlog::info("[smf] typed {} for {} -> {}", a_s.typed, a_s.k, a_s.v);
					Send("slider-set", { { "k", a_s.k }, { "v", a_s.v }, { "final", true } });
				}
			}
			Rect("t:" + a_s.k);
			IG::PopID();
		}

		bool Chip(const char* a_label, bool a_on)
		{
			return Common::Chip(a_label, a_on);
		}

		bool ChipDraw(const char* a_label, bool a_on)
		{
			if (a_on) {
				IG::PushStyleColor(IG::ImGuiCol_Button, Theme::Color::RowSelected());
				IG::PushStyleColor(IG::ImGuiCol_Text, Theme::Color::Accent());
			}
			IG::PushStyleVar(IG::ImGuiStyleVar_FrameRounding, 4.0f);
			const bool hit = IG::Button(a_label);
			IG::PopStyleVar();
			if (a_on) {
				IG::PopStyleColor(2);
			}
			return hit;
		}

		// The panel's size (panel.js): the bounds are a guard, the step the
		// page's.
		constexpr float kScaleMin = 0.8f;
		constexpr float kScaleMax = 2.5f;
		constexpr float kScaleStep = 0.1f;

		// "In RaceMenu" (delegate.js): one row a door, Open hands over to
		// RaceMenu with the door's key (Switcher, RaceMenuTabs::Select). The web
		// panel keeps it in the Race category, beside the race picker
		// (groups.js), and so does this view: a section of its own there (D325).
		void DrawDelegate()
		{
			const auto* style = IG::GetStyle();
			const float openW = IG::CalcTextSize("Open").x + style->FramePadding.x * 2.0f;
			for (const auto& d : g_doors) {
				IG::PushID(d.key.c_str());
				IG::AlignTextToFramePadding();
				IG::TextUnformatted(d.label.c_str());
				IG::SameLine((std::max)(IG::GetContentRegionMax().x - openW, IG::GetCursorPosX()));
				if (IG::Button("Open")) {
					spdlog::info("[smf] view: in-racemenu open {} - show-racemenu", d.key);
					Send("show-racemenu", { { "for", d.key } });
				}
				Rect("door:" + d.key);
				IG::SetItemTooltip("Opens RaceMenu (F4 comes back)");
				IG::TextDisabled("%s", d.note.c_str());
				IG::PopID();
			}
		}

		// Settings (D132): Debug - the bridge and the versions (panel.js) - and
		// the panel's size. A bridge in trouble also marks the footer's button
		// (D133).
		bool BridgeTrouble(std::string& a_text)
		{
			if (g_helloed) {
				a_text = g_compatible ? "connected" : "version mismatch";
				return !g_compatible;
			}
			if (Clock::now() - g_helloAskedAt > std::chrono::seconds(3)) {
				a_text = "no answer";
				return true;
			}
			a_text = "connecting";
			return false;
		}

		void StepScale(int a_dir)
		{
			const float next = std::round((g_scaleShown + static_cast<float>(a_dir) * kScaleStep) / kScaleStep) * kScaleStep;
			const float to = std::round((std::clamp)(next, kScaleMin, kScaleMax) * 100.0f) / 100.0f;
			spdlog::info("[smf] view: panel scale asked {:.2f} -> {:.2f} (settings-set)", g_scaleShown, to);
			Send("settings-set", { { "key", "panelScale" }, { "value", static_cast<double>(to) } });
		}

		// ---------------------------------------------------------------- the keys
		// The page's sections (actorkey.js), on the same messages
		// (Panel/ActorKey.h): the key that opens the actor panel, and the one
		// that opens the character editor on an NPC (D391).
		struct KeyState
		{
			const char*       prefix;
			const char*       title;
			const char*       about;
			std::string       text;
			std::string       reset;
			int               modifiers = 0;
			bool              listening = false;
			std::string       why;
			std::string       warn;
			bool              focus = false;  // the focus goes back to Change
			Clock::time_point until{};        // the press that was captured is not also a click
		};
		KeyState g_actorKey{ "actor-key", "Actor panel key", "Opens and closes the skin and body panel in the game world.", "F10",
			"F10" };
		KeyState g_npcKey{ "npc-key", "Character editor key",
			"Opens the character editor on the NPC under the crosshair. With the console open, on the one selected in it.", "F11", "F11" };

		// While Settings waits for a key, and for the moment after it: the key
		// pressed is the answer, and no shortcut of the view acts on it.
		bool CapturingKey()
		{
			const auto now = Clock::now();
			return g_actorKey.listening || g_npcKey.listening || now < g_actorKey.until || now < g_npcKey.until;
		}

		// ----------------------------------------------- arrows between windows
		//
		// The view is three ImGui windows (the panel, the belt, the stage bar)
		// and ImGui's keyboard navigation stays inside the focused one. An
		// arrow pressed at the edge of one - the focused item did not move -
		// hands the focus to the window on that side, and the next arrow
		// walks in it (1.8.0 E23). The navigation itself is SMF's: nothing
		// here switches it on or off.

		enum class Section
		{
			kNone,
			kPanel,
			kBelt,
			kStage,
		};

		const char* SectionName(Section a_s)
		{
			switch (a_s) {
			case Section::kPanel:
				return "panel";
			case Section::kBelt:
				return "belt";
			case Section::kStage:
				return "stagebar";
			default:
				return "none";
			}
		}

		const char* SectionWindow(Section a_s)
		{
			switch (a_s) {
			case Section::kPanel:
				return "##lifecast-panel";
			case Section::kBelt:
				return "##lifecast-belt";
			case Section::kStage:
				return "##lifecast-stagebar";
			default:
				return nullptr;
			}
		}

		const char* KeyName(IG::ImGuiKey a_k)
		{
			switch (a_k) {
			case IG::ImGuiKey_LeftArrow:
				return "left";
			case IG::ImGuiKey_RightArrow:
				return "right";
			case IG::ImGuiKey_UpArrow:
				return "up";
			case IG::ImGuiKey_DownArrow:
				return "down";
			default:
				return "?";
			}
		}

		struct NavWait
		{
			Section       from = Section::kNone;
			IG::ImGuiKey  key = IG::ImGuiKey_None;
			IG::ImGuiID   id = 0;
			int           frames = 0;
		};

		Section       g_navFocused = Section::kNone;  // the view's window with the focus, this frame
		Section       g_beltFrom = Section::kNone;    // where the belt was entered from: its up goes back there
		NavWait       g_navWait;
		std::uint32_t g_navCrossings = 0;
		bool          g_navFlagsLogged = false;

		// Called right after a window's Begin.
		void NoteFocus(Section a_s)
		{
			if (IG::IsWindowFocused(IG::ImGuiFocusedFlags_RootAndChildWindows)) {
				g_navFocused = a_s;
			}
		}

		// The window on a_key's side of a_from; kNone when there is none.
		// The screen: the panel on the left over the belt, the stage bar
		// right of it over the belt, the belt along the whole bottom.
		Section Neighbour(Section a_from, IG::ImGuiKey a_key, bool a_panelOpen)
		{
			switch (a_from) {
			case Section::kPanel:
				return a_key == IG::ImGuiKey_DownArrow  ? Section::kBelt :
				       a_key == IG::ImGuiKey_RightArrow ? Section::kStage :
				                                          Section::kNone;
			case Section::kStage:
				return a_key == IG::ImGuiKey_DownArrow                ? Section::kBelt :
				       a_key == IG::ImGuiKey_LeftArrow && a_panelOpen ? Section::kPanel :
				                                                        Section::kNone;
			case Section::kBelt:
				if (a_key != IG::ImGuiKey_UpArrow) {
					return Section::kNone;
				}
				if (g_beltFrom == Section::kStage || !a_panelOpen) {
					return Section::kStage;
				}
				return Section::kPanel;
			default:
				return Section::kNone;
			}
		}

		// Once a frame, after the three windows ended.
		void NavBridge(const IG::ImGuiIO* a_io, bool a_panelOpen)
		{
			if (!g_navFlagsLogged) {
				g_navFlagsLogged = true;
				spdlog::info("[smf] nav: keyboard navigation {} (io ConfigFlags {:#x})",
					(a_io->ConfigFlags & IG::ImGuiConfigFlags_NavEnableKeyboard) ? "on" : "off", a_io->ConfigFlags);
			}
			const bool used = g_arrowUsed;
			g_arrowUsed = false;
			// A field taking typing keeps its arrows (E17), and neither a
			// popup, a held widget nor Settings waiting for a key moves away.
			const bool quiet = a_io->WantTextInput || CapturingKey() || g_havePopup || IG::IsAnyItemActive();
			if (g_navWait.from != Section::kNone) {
				if (quiet || g_navFocused != g_navWait.from) {
					g_navWait = {};
				} else if (++g_navWait.frames >= 2) {
					// ImGui moves the focus the frame after the press; still
					// on the same item two frames later is the edge.
					const auto wait = g_navWait;
					g_navWait = {};
					if (IG::GetFocusID() == wait.id) {
						const auto to = Neighbour(wait.from, wait.key, a_panelOpen);
						if (to != Section::kNone) {
							IG::SetWindowFocus(SectionWindow(to));
							if (to == Section::kBelt) {
								g_beltFrom = wait.from;
							}
							++g_navCrossings;
							spdlog::info("[smf] nav: {} -> {} by {} (edge at item {:08X})", SectionName(wait.from),
								SectionName(to), KeyName(wait.key), wait.id);
						}
					}
				}
				return;
			}
			if (quiet || used || g_navFocused == Section::kNone) {
				return;
			}
			for (const auto key : { IG::ImGuiKey_LeftArrow, IG::ImGuiKey_RightArrow, IG::ImGuiKey_UpArrow, IG::ImGuiKey_DownArrow }) {
				if (IG::IsKeyPressed(key, false)) {
					g_navWait = { g_navFocused, key, IG::GetFocusID(), 0 };
					break;
				}
			}
			if (IG::IsKeyPressed(IG::ImGuiKey_Enter, false) || IG::IsKeyPressed(IG::ImGuiKey_KeypadEnter, false)) {
				spdlog::info("[smf] nav: enter in {} on item {:08X}", SectionName(g_navFocused), IG::GetFocusID());
			}
		}

		void OnKey(KeyState& a_k, const json& a_data)
		{
			const bool was = a_k.listening;
			a_k.text = a_data.value("text", std::string("?"));
			a_k.reset = a_data.value("reset", a_k.reset);
			a_k.modifiers = a_data.value("modifiers", 0);
			a_k.listening = a_data.value("listening", false);
			a_k.why = a_data.value("why", std::string());
			a_k.warn = a_data.value("warn", std::string());
			if (was && !a_k.listening) {
				a_k.focus = true;
				a_k.until = Clock::now() + std::chrono::milliseconds(300);
			}
			Common::LayoutSoon();
		}

		void DrawKey(KeyState& a_k)
		{
			const std::string p = a_k.prefix;
			Theme::Group(a_k.title);
			IG::TextDisabled("%s", a_k.about);
			const bool listening = a_k.listening;
			if (listening) {
				if (const int dik = Keys::PressedNow()) {
					Send(p + "-heard", { { "dik", dik } });
				}
			}
			IG::TextUnformatted(listening ? "Press a key (Esc cancels)" : a_k.text.c_str());
			Rect(p + "-text");
			const bool quiet = CapturingKey() && !listening;
			const bool byKey = listening && Keys::PressedNow() != 0;
			const std::string change = std::string(listening ? "Cancel" : "Change") + "###" + p + "-change";
			if (IG::Button(change.c_str()) && !quiet && !byKey) {
				Send(p + "-listen", { { "on", !listening } });
			}
			Rect(p + "-change");
			if (a_k.focus) {
				a_k.focus = false;
				IG::SetKeyboardFocusHere(-1);
			}
			IG::SameLine();
			const std::string reset = "Reset to " + a_k.reset + "###" + p + "-reset";
			if (IG::Button(reset.c_str()) && !CapturingKey()) {
				Send(p + "-reset");
			}
			Rect(p + "-reset");
			IG::BeginDisabled(listening);
			const struct
			{
				const char* label;
				int         bit;
				const char* rect;
			} boxes[] = { { "Shift", ActorProtocol::kShift, "-shift" }, { "Ctrl", ActorProtocol::kCtrl, "-ctrl" },
				{ "Alt", ActorProtocol::kAlt, "-alt" } };
			for (const auto& b : boxes) {
				if (b.bit != ActorProtocol::kShift) {
					IG::SameLine();
				}
				bool              on = (a_k.modifiers & b.bit) != 0;
				const std::string label = std::string(b.label) + "##" + p;
				if (IG::Checkbox(label.c_str(), &on) && !quiet) {
					Send(p + "-set", { { "modifiers", a_k.modifiers ^ b.bit } });
				}
				Rect(p + b.rect);
			}
			IG::EndDisabled();
			if (!a_k.why.empty()) {
				IG::PushTextWrapPos(0.0f);
				IG::TextColored(Theme::Color::Bad(), "%s", a_k.why.c_str());
				IG::PopTextWrapPos();
				Rect(p + "-why");
			}
			if (!a_k.warn.empty()) {
				IG::PushTextWrapPos(0.0f);
				IG::TextColored(Theme::Color::Warn(), "%s", a_k.warn.c_str());
				IG::PopTextWrapPos();
				Rect(p + "-warn");
			}
		}

		void DrawSettings()
		{
			std::string status;
			const bool  trouble = BridgeTrouble(status);
			Theme::Group("Debug");
			IG::TextDisabled("Bridge");
			IG::SameLine();
			IG::TextColored(trouble ? Theme::Color::Bad() : Theme::Color::Accent(), "%s", status.c_str());
			Rect("bridge-status");
			IG::TextDisabled("view %s / dll %s / protocol %u", Version::kString, g_dll.c_str(), static_cast<unsigned>(Bridge::kProtocolVersion));
			Rect("versions");
			IG::Separator();
			Theme::Group("Panel size");
			IG::BeginDisabled(g_scaleShown <= kScaleMin + 0.001f);
			if (IG::Button("-###scale-down")) {
				StepScale(-1);
			}
			Rect("scale-down");
			IG::SetItemTooltip("Smaller");
			IG::EndDisabled();
			IG::SameLine();
			IG::Text("%d%%", static_cast<int>(std::lround(g_scaleShown * 100.0f)));
			Rect("scale-value");
			IG::SameLine();
			IG::BeginDisabled(g_scaleShown >= kScaleMax - 0.001f);
			if (IG::Button("+###scale-up")) {
				StepScale(1);
			}
			Rect("scale-up");
			IG::SetItemTooltip("Bigger");
			IG::EndDisabled();
			IG::Separator();
			DrawKey(g_actorKey);
			if constexpr (Edit::NpcProtocol::kInThisDll) {
				IG::Separator();
				DrawKey(g_npcKey);
			}
		}

		// ----------------------------------------------------------- sections
		// The page's sections, built by the view from the same data (D325):
		// the key and title each is mounted under on the page, the group
		// groups.js gives that key, and the rows the page counts in it
		// (".slider", belt.js). A category of the belt shows ONE of its
		// sections at a time, with the others as chips (belt.js, D119, D316).
		enum class RegionKind
		{
			kComposite,  // film rows, look controls and tint layers (sliders.js, look.js, tints.js)
			kMorphNone,
			kRacePresets,
			kTints,
			kArea,
			kSex,
			kRace,
			kDelegate,
			kObody,
			kPresets
		};

		struct Region
		{
			std::string   key;
			std::string   title;
			RegionKind          kind = RegionKind::kComposite;
			std::string   part;  // kArea: the paint area's key
			int           group = Groups::kNone;
			int           rank = 0;
			std::uint32_t mounted = 0;
			int           rows = 0;
		};

		// The sections that exist from the start and take look controls and
		// tint layers: look.js SECTIONS and FACE_LISTS, and the face parts
		// sliders.js slots. Inside one: the game's sliders, the look's
		// controls, the tab's sliders, then the tint layers (the page's
		// order: sliders.js head, look.js, sliders.js tail, tints.js).
		struct FixedSection
		{
			const char* key;
			const char* title;
			const char* look[3];
		};
		constexpr FixedSection kFixedSections[] = {
			{ "look:Body", "Weight", { "weight" } },
			{ "look:Hair", "Hair", { "hair", "hair-color", "facial-hair" } },
			{ "look:Features", "Features", { "scar", "complexion" } },
			{ "face:Nose", "Nose", { "nose-type" } },
			{ "face:Jaw", "Jaw", {} },
			{ "face:Cheekbones", "Cheekbones", {} },
			{ "face:Eyes", "Eyes", { "eye-shape", "eyes" } },
			{ "face:Brows", "Brows", { "brows" } },
			{ "face:Mouth", "Mouth", { "mouth-shape" } },
			{ "face:Chin", "Chin", {} },
		};

		const FixedSection* FixedOf(std::string_view a_key)
		{
			for (const auto& f : kFixedSections) {
				if (a_key == f.key) {
					return &f;
				}
			}
			return nullptr;
		}

		// tints.js HOME: the layers that sit in the section of the part of the
		// face they colour; the rest stay in Skin & Tints.
		struct TintHome
		{
			const char* layer;
			const char* section;
		};
		constexpr TintHome kTintHome[] = {
			{ "lips", "face:Mouth" },
			{ "cheeks", "face:Cheekbones" },
			{ "cheeks-lower", "face:Cheekbones" },
			{ "eye-socket-upper", "face:Eyes" },
			{ "eye-socket-lower", "face:Eyes" },
			{ "eyeliner", "face:Eyes" },
			{ "nose", "face:Nose" },
			{ "chin", "face:Chin" },
		};

		std::string_view TintHomeOf(std::string_view a_layer)
		{
			for (const auto& h : kTintHome) {
				if (a_layer == h.layer) {
					return h.section;
				}
			}
			return "tints";
		}

		// overlays.js SECTION_KEY: face paint goes with the face's key, so that
		// groups.js puts it in Skin & Paint by name.
		std::string AreaKey(const std::string& a_area)
		{
			return a_area == "body" ? "overlay:body" :
			       a_area == "hand" ? "overlay:hand" :
			       a_area == "foot" ? "overlay:foot" :
			       a_area == "face" ? "face:paint" :
			                          "overlay:" + a_area;
		}

		// sliders.js NONE_AFTER_MS: no mod tab is believed only after six
		// seconds of none.
		bool MorphNone()
		{
			// Over an NPC the DLL leaves out the tab of a mod it can not write
			// (D427): no tab there does not mean no mod.
			return g_slidersReady && g_noneArmed && !Common::NpcMode() && Clock::now() - g_noneSince >= std::chrono::seconds(6);
		}

		constexpr const char* kEmptyTab =
			"RaceMenu has this tab and it holds nothing right now. What goes in it is the mod's own decision - some add "
			"theirs for one sex only.";
		constexpr const char* kNoMorphs =
			"There are no body morph sliders in this installation: no mod has added any to RaceMenu. A mod that adds them "
			"for one sex only shows nothing here for the other.";

		// Every section there is now, in the page's order (controls.js
		// arrange(): setOrder's rank, then the mounting order). Built every
		// frame from the modules' state: tens of entries.
		std::vector<Region> Regions()
		{
			std::vector<Region> out;
			const auto          tints = Skin::TintLayers();
			auto add = [&](const std::string& a_key, const std::string& a_title, RegionKind a_kind, int a_rows,
						   const std::string& a_part = std::string()) {
				Region r;
				r.key = a_key;
				r.title = a_title;
				r.kind = a_kind;
				r.part = a_part;
				r.group = Groups::Of(a_key);
				r.rank = Groups::Rank(a_key);
				r.mounted = Mount(a_key);
				r.rows = a_rows;
				out.push_back(std::move(r));
			};
			for (const auto& f : kFixedSections) {
				int rows = FilmRows(FilmOf(f.key));
				for (const auto* l : f.look) {
					rows += l ? 1 : 0;
				}
				for (const auto& t : tints) {
					rows += TintHomeOf(t.key) == f.key ? t.rows : 0;
				}
				add(f.key, f.title, RegionKind::kComposite, rows);
			}
			int own = 0;
			for (const auto& t : tints) {
				own += TintHomeOf(t.key) == "tints" ? t.rows : 0;
			}
			add("tints", "Skin & Tints", RegionKind::kTints, own);
			for (const auto& a : Skin::PaintAreas()) {
				add(AreaKey(a.key), a.label, RegionKind::kArea, a.rows, a.key);
			}
			add("face:RacePresets", "Face Presets", RegionKind::kRacePresets, 1);
			add("race", "Race", RegionKind::kRace, 0);
			add("sex", "Sex", RegionKind::kSex, 0);
			if (Skin::BodyPresent()) {
				add("obody", "OBody", RegionKind::kObody, 0);
			}
			for (const auto& f : g_film) {
				const int rows = FilmRows(&f);
				if (!FixedOf(f.key) && (rows > 0 || f.modTab)) {
					add(f.key, f.title, RegionKind::kComposite, rows);
				}
			}
			if (MorphNone()) {
				add("morph:none", "Body morphs", RegionKind::kMorphNone, 0);
			}
			add("presets", "Presets", RegionKind::kPresets, 0);
			add("delegate", "In RaceMenu", RegionKind::kDelegate, 0);
			// D389: over an NPC, what only the player has is not drawn (the DLL
			// refuses it as well).
			if (g_npc.on) {
				std::erase_if(out, [](const Region& r) {
					return r.kind == RegionKind::kTints || r.kind == RegionKind::kRacePresets || r.kind == RegionKind::kRace ||
					       r.kind == RegionKind::kSex || r.kind == RegionKind::kDelegate;
				});
			}
			std::stable_sort(out.begin(), out.end(), [](const Region& a, const Region& b) {
				return a.rank != b.rank ? a.rank < b.rank : a.mounted < b.mounted;
			});
			return out;
		}

		std::vector<const Region*> InGroup(const std::vector<Region>& a_all, int a_group)
		{
			std::vector<const Region*> in;
			for (const auto& r : a_all) {
				if (r.group == a_group) {
					in.push_back(&r);
				}
			}
			return in;
		}

		// The belt's categories one after the other (a group shows up once,
		// where its first section falls - controls.js arrange()).
		std::vector<const Region*> InBeltOrder(const std::vector<Region>& a_all)
		{
			std::vector<const Region*> in;
			for (int g = 0; g < Groups::kBelt; ++g) {
				const auto part = InGroup(a_all, g);
				in.insert(in.end(), part.begin(), part.end());
			}
			return in;
		}

		// What the search field holds, as search.js reads it: trimmed, lower case.
		std::string Find()
		{
			std::string s = Lower(g_search);
			const auto  a = s.find_first_not_of(' ');
			if (a == std::string::npos) {
				return std::string();
			}
			return s.substr(a, s.find_last_not_of(' ') - a + 1);
		}

		bool Filtering()
		{
			return g_changedOnly || !Find().empty();
		}

		// search.js: a row shows when its name or its section's title holds
		// the words, and, with the filter on, when it moved. The view's search
		// and filter look at the film's sliders (D313).
		bool Shows(const Slider& a_s, const std::string& a_find, bool a_titleHit)
		{
			return (a_find.empty() || a_titleHit || a_s.lower.find(a_find) != std::string::npos) &&
			       (!g_changedOnly || Changed(a_s));
		}

		bool TitleHit(const Region& a_r, const std::string& a_find)
		{
			return !a_find.empty() && Lower(a_r.title).find(a_find) != std::string::npos;
		}

		// The counter (search.js), shown while more than one section is on
		// screen (All, a search, Changed - belt.js). "N changed of M" with the
		// filter, "M of T sliders" with a search - over the sliders those
		// reach (D313) -, "T sliders in S sections" otherwise, T being every
		// row the page counts (D325). Logged once per change.
		std::string Counter(const std::vector<Region>& a_all, const std::string& a_find)
		{
			std::string text;
			std::string shown;
			if (!a_find.empty() || g_changedOnly) {
				std::size_t total = 0;
				std::size_t matched = 0;
				std::size_t changedMatched = 0;
				std::size_t named = 0;
				for (const auto* r : InBeltOrder(a_all)) {
					const Film* f = FilmOf(r->key);
					if (!f) {
						continue;
					}
					const bool hit = TitleHit(*r, a_find);
					auto       count = [&](std::size_t a_i) {
						const auto& s = g_sliders[a_i];
						++total;
						if (!a_find.empty() && !hit && s.lower.find(a_find) == std::string::npos) {
							return;
						}
						++matched;
						changedMatched += Changed(s) ? 1 : 0;
						if (Shows(s, a_find, hit) && named < 12) {
							shown += fmt::format("{}'{}'", named++ ? ", " : "", s.shown);
						}
					};
					for (const auto i : f->head) {
						count(i);
					}
					for (const auto i : f->rows) {
						count(i);
					}
				}
				text = g_changedOnly ? fmt::format("{} changed of {}", changedMatched, matched) :
				                       fmt::format("{} of {} sliders", matched, total);
			} else {
				int total = 0;
				int sections = 0;
				for (const auto* r : InBeltOrder(a_all)) {
					total += r->rows;
					sections += r->rows > 0 ? 1 : 0;
				}
				text = fmt::format("{} sliders in {} sections", total, sections);
			}
			if (const auto key = text + "|" + a_find + "|" + shown; key != g_counterFor) {
				g_counterFor = key;
				spdlog::info("[smf] view: sliders counter '{}' (search '{}', changed filter {}){}{}", text, a_find,
					g_changedOnly ? "on" : "off", shown.empty() ? "" : " - rows shown: ", shown);
			}
			return text;
		}

		// The head of a belt category: the search and the "Changed" filter
		// (D129's finder, D313), and the counter when more than one section
		// is on screen.
		void DrawSearchHead(const std::vector<Region>& a_all, bool a_wide)
		{
			const auto* style = IG::GetStyle();
			const float changedW = IG::CalcTextSize("Changed").x + style->FramePadding.x * 2.0f;
			IG::SetNextItemWidth((std::max)(IG::GetContentRegionAvail().x - changedW - style->ItemSpacing.x, Theme::Px(60.0f)));
			if (IG::InputTextWithHint("##search", "Search sliders", g_search, sizeof(g_search),
					IG::ImGuiInputTextFlags_CallbackCharFilter, &DeadKeys::Filter)) {
				spdlog::info("[smf] search field '{}' hex [{}]", g_search, Hex(g_search));
			}
			Rect("search");
			IG::SameLine();
			if (ChipDraw("Changed###filter-changed", g_changedOnly)) {
				g_changedOnly = !g_changedOnly;
				spdlog::info("[smf] view: changed filter {}", g_changedOnly ? "on" : "off");
				Common::LayoutSoon();
			}
			Rect("filter-changed");
			IG::SetItemTooltip("Only the sliders that moved since the editor first read them");
			if (a_wide && g_slidersReady) {
				IG::TextDisabled("%s", Counter(a_all, Find()).c_str());
				Rect("row-counter");
			}
		}

		void DrawComposite(const Region& a_r)
		{
			const FixedSection* fixed = FixedOf(a_r.key);
			const Film*  film = FilmOf(a_r.key);
			if (!g_slidersReady && !fixed) {
				IG::TextDisabled("Reading RaceMenu's sliders...");
				return;
			}
			if (film) {
				for (const auto i : film->head) {
					DrawRow(g_sliders[i]);
				}
			}
			if (fixed && fixed->look[0] && !Face::LookReady()) {
				IG::TextDisabled("Reading the character's look...");
			}
			if (fixed) {
				for (const auto* l : fixed->look) {
					if (l) {
						Face::DrawLookRow(l);
					}
				}
			}
			if (film) {
				for (const auto i : film->rows) {
					DrawRow(g_sliders[i]);
				}
			}
			for (const auto& t : Skin::TintLayers()) {
				if (TintHomeOf(t.key) == a_r.key) {
					Skin::DrawTintLayer(t.key);
				}
			}
			if (film && film->modTab && FilmRows(film) == 0) {
				IG::TextWrapped("%s", kEmptyTab);
			}
		}

		void DrawOwnTints()
		{
			bool any = false;
			for (const auto& t : Skin::TintLayers()) {
				if (TintHomeOf(t.key) == "tints") {
					Skin::DrawTintLayer(t.key);
					any = true;
				}
			}
			if (!any) {
				Skin::DrawTintStatus();
			}
		}

		// One section. a_flat: drawn among others (All), so a list inside it
		// takes a height of its own instead of what is left of the panel.
		void DrawRegion(const Region& a_r, bool a_flat)
		{
			const float list = a_flat ? Theme::Px(220.0f) : 0.0f;
			IG::PushID(a_r.key.c_str());
			switch (a_r.kind) {
			case RegionKind::kComposite:
				DrawComposite(a_r);
				break;
			case RegionKind::kMorphNone:
				IG::TextWrapped("%s", kNoMorphs);
				break;
			case RegionKind::kRacePresets:
				Face::DrawRacePresets(list);
				break;
			case RegionKind::kTints:
				DrawOwnTints();
				break;
			case RegionKind::kArea:
				Skin::DrawPaintArea(a_r.part);
				break;
			case RegionKind::kSex:
				Face::DrawSex();
				break;
			case RegionKind::kRace:
				Face::DrawRace(list);
				break;
			case RegionKind::kDelegate:
				DrawDelegate();
				break;
			case RegionKind::kObody:
				Skin::DrawBody(list);
				break;
			case RegionKind::kPresets:
				break;
			}
			IG::PopID();
		}

		// A search or the filter: every section with a slider that matches,
		// under its title (search.js), in the belt's order.
		void DrawResults(const std::vector<Region>& a_all, const std::string& a_find)
		{
			bool any = false;
			for (const auto* r : InBeltOrder(a_all)) {
				const Film* f = FilmOf(r->key);
				if (!f) {
					continue;
				}
				const bool hit = TitleHit(*r, a_find);
				bool       headed = false;
				auto       row = [&](std::size_t a_i) {
					auto& s = g_sliders[a_i];
					if (!Shows(s, a_find, hit)) {
						return;
					}
					if (!headed) {
						Theme::Group(r->title.c_str());
						headed = true;
					}
					DrawRow(s);
				};
				for (const auto i : f->head) {
					row(i);
				}
				for (const auto i : f->rows) {
					row(i);
				}
				any = any || headed;
			}
			if (!any) {
				IG::TextDisabled("No slider matches.");
			}
		}

		// All: every section of the belt's categories, one under the other; a
		// category's heading only when it has more than one (controls.js).
		void DrawAll(const std::vector<Region>& a_all)
		{
			for (int g = 0; g < Groups::kBelt; ++g) {
				const auto in = InGroup(a_all, g);
				if (in.size() > 1) {
					Theme::SectionTitle(Groups::Title(g));
				}
				for (const auto* r : in) {
					Theme::Group(r->title.c_str());
					DrawRegion(*r, true);
					IG::Separator();
				}
			}
		}

		// belt.js choose(): a category re-opens on the section last shown in
		// it, else on its first.
		std::string KeptRegion(const std::vector<const Region*>& a_in, int a_cat)
		{
			const auto& kept = g_lastRegion[a_cat];
			for (const auto* r : a_in) {
				if (r->key == kept) {
					return kept;
				}
			}
			return a_in.empty() ? std::string() : a_in.front()->key;
		}

		const char* CategoryName(int a_cat)
		{
			return a_cat == kCatAll ? "All" : a_cat == kCatNone ? "none" : Groups::Title(a_cat);
		}

		void LogCategory(const std::vector<Region>& a_all, const char* a_from)
		{
			const auto  in = g_cat == kCatAll ? InBeltOrder(a_all) : InGroup(a_all, g_cat);
			std::string list;
			for (const auto* r : in) {
				list += fmt::format("{}{} {}", list.empty() ? "" : ", ", r->key, r->rows);
			}
			spdlog::info("[smf] category {}: {} | region {} ({})", CategoryName(g_cat), list.empty() ? "no section" : list,
				g_cat == kCatAll ? "all" : g_region.empty() ? "none" : g_region, a_from);
		}

		// belt.js choose(): a second click on the open category closes it.
		void ChooseCategory(const std::vector<Region>& a_all, int a_cat, const char* a_from)
		{
			if (a_cat == kCatAll) {
				g_cat = g_cat == kCatAll ? kCatNone : kCatAll;
			} else {
				g_cat = g_cat == a_cat ? kCatNone : a_cat;
				if (g_cat != kCatNone) {
					g_region = KeptRegion(InGroup(a_all, g_cat), g_cat);
				}
			}
			if (g_cat == kCatNone) {
				spdlog::info("[smf] view: category none (closed by its {})", a_from);
			} else {
				LogCategory(a_all, a_from);
			}
			Common::LayoutSoon();
		}

		// belt.js openRegion(): one section of one category, from a quick
		// button; pressed again, closes.
		void OpenRegion(const std::vector<Region>& a_all, int a_cat, const std::string& a_key, const char* a_from)
		{
			if (g_cat == a_cat && g_region == a_key) {
				g_cat = kCatNone;
				spdlog::info("[smf] view: category none (closed by its {})", a_from);
			} else {
				g_cat = a_cat;
				g_region = a_key;
				g_lastRegion[a_cat] = a_key;
				LogCategory(a_all, a_from);
			}
			Common::LayoutSoon();
		}

		// Settings (D132, D312) opens from the footer's button.
		void OpenSettings()
		{
			spdlog::info("[smf] category Settings: debug (footer button){}", g_cat == Groups::kSettings ? ", already open" : "");
			g_cat = Groups::kSettings;
			Common::LayoutSoon();
		}

		// The sister sections as chips at the head of the region (belt.js
		// #regions), wrapping.
		void DrawRegionChips(const std::vector<const Region*>& a_in)
		{
			const auto* style = IG::GetStyle();
			const float right = IG::GetCursorScreenPos().x + IG::GetContentRegionAvail().x;
			bool        first = true;
			for (const auto* r : a_in) {
				const float w = IG::CalcTextSize(r->title.c_str()).x + style->FramePadding.x * 2.0f;
				if (!first) {
					IG::SameLine(0.0f, Theme::Px(4.0f));
					if (IG::GetCursorScreenPos().x + w > right) {
						IG::NewLine();
					}
				}
				first = false;
				const auto label = fmt::format("{}###region-{}", r->title, r->key);
				if (Chip(label.c_str(), g_region == r->key) && g_region != r->key) {
					g_region = r->key;
					g_lastRegion[g_cat] = r->key;
					spdlog::info("[smf] view: region {} ({} rows, chip)", r->key, r->rows);
					Common::LayoutSoon();
				}
				Rect("region:" + r->key);
			}
		}

		std::string Upper(std::string a_s)
		{
			for (auto& c : a_s) {
				c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
			}
			return a_s;
		}

		constexpr const char* kCatRects[] = { "cat:skin-paint", "cat:morphs", "cat:head", "cat:body", "cat:race", "cat:all" };

		// The belt's categories (.belt-cat), groups.js's names and All, each
		// with its number (belt.js: the ".slider" rows of its sections; none
		// written for zero). The line is logged whenever it changes, and on
		// every open of the view.
		void DrawCategories(const std::vector<Region>& a_all)
		{
			int counts[Groups::kBelt + 1] = {};
			int sections[Groups::kBelt + 1] = {};
			for (const auto& r : a_all) {
				if (r.group >= 0 && r.group < Groups::kBelt) {
					counts[r.group] += r.rows;
					++sections[r.group];
				}
				counts[Groups::kBelt] += r.rows;
				++sections[Groups::kBelt];
			}
			// D389: over an NPC a category left with no section (Race: race and
			// sex are the player's) is not drawn, never an endless "Reading".
			const bool npc = Common::NpcMode();
			const auto hidden = [&](int a_i) { return npc && a_i < Groups::kBelt && sections[a_i] == 0; };
			if (npc && g_cat >= 0 && g_cat < Groups::kBelt && hidden(g_cat)) {
				spdlog::info("[smf] category {}: no section over an NPC - closed", CategoryName(g_cat));
				g_cat = kCatNone;
			}
			std::string line;
			for (int i = 0; i <= Groups::kBelt; ++i) {
				line += fmt::format("{}{} {}{}", i ? ", " : "", i == Groups::kBelt ? "All" : Groups::Title(i), counts[i],
					hidden(i) ? " (not drawn over an NPC)" : "");
			}
			line += fmt::format("; quick Presets{}{}", Skin::BodyPresent() ? ", OBody" : "", npc ? "" : ", Sculpt");
			if (line != g_beltFor) {
				g_beltFor = line;
				spdlog::info("[smf] belt: {}", line);
			}

			auto* dl = IG::GetWindowDrawList();
			int   drawn = 0;
			for (int i = 0; i <= Groups::kBelt; ++i) {
				if (hidden(i)) {
					continue;
				}
				const int  cat = i == Groups::kBelt ? kCatAll : i;
				const auto name = Upper(i == Groups::kBelt ? "All" : Groups::Title(i));
				const auto label = counts[i] > 0 ? fmt::format("{}  {}###{}", name, counts[i], kCatRects[i]) :
				                                   fmt::format("{}###{}", name, kCatRects[i]);
				if (drawn++ > 0) {
					IG::SameLine(0.0f, Theme::Px(2.0f));
				}
				const bool on = g_cat == cat;
				IG::PushStyleColor(IG::ImGuiCol_Text, on ? Theme::Color::Accent() : Theme::Color::TextDim());
				IG::PushStyleColor(IG::ImGuiCol_ButtonHovered, IG::ImVec4{ 0.0f, 0.0f, 0.0f, 0.0f });
				IG::PushStyleColor(IG::ImGuiCol_ButtonActive, IG::ImVec4{ 0.0f, 0.0f, 0.0f, 0.0f });
				IG::PushStyleVar(IG::ImGuiStyleVar_FrameBorderSize, 0.0f);
				IG::PushStyleVar(IG::ImGuiStyleVar_FramePadding, IG::ImVec2{ Theme::Px(10.0f), Theme::Px(7.0f) });
				const bool hit = IG::Button(label.c_str());
				IG::PopStyleVar(2);
				IG::PopStyleColor(3);
				const auto a = IG::GetItemRectMin();
				const auto b = IG::GetItemRectMax();
				if (on) {
					const float t = Theme::Px(2.0f);
					IG::ImDrawListManager::AddRectFilled(dl, IG::ImVec2{ a.x, b.y - t }, IG::ImVec2{ b.x, b.y },
						IG::ColorConvertFloat4ToU32(Theme::Color::Accent()), 0.0f, 0);
				} else if (IG::IsItemHovered()) {
					// .belt-cat:hover lights the word; ImGui has no per-item text hover colour, so a hairline marks it
					IG::ImDrawListManager::AddRectFilled(dl, IG::ImVec2{ a.x, b.y - 1.0f }, IG::ImVec2{ b.x, b.y },
						IG::ColorConvertFloat4ToU32(Theme::Color::Text()), 0.0f, 0);
				}
				Rect(kCatRects[i]);
				if (hit) {
					ChooseCategory(a_all, cat, "category button");
				}
			}
		}

		// The always-visible buttons after the categories (belt.js QUICK, D126,
		// D312): Presets opens its section from anywhere, OBody the Body
		// category on its OBody section (only while that section exists,
		// D007), Sculpt hands over to RaceMenu.
		void DrawQuick(const std::vector<Region>& a_all)
		{
			IG::SameLine(0.0f, Theme::Px(10.0f));
			IG::TextDisabled("|");  // .belt-sep
			IG::SameLine(0.0f, Theme::Px(4.0f));
			if (IG::Button("Presets###quick-presets")) {
				OpenRegion(a_all, Groups::kPresets, "presets", "quick button");
			}
			Rect("quick-presets");
			if (Skin::BodyPresent()) {
				IG::SameLine(0.0f, Theme::Px(4.0f));
				if (IG::Button("OBody###quick-obody")) {
					OpenRegion(a_all, Groups::kBody, "obody", "quick button");
				}
				Rect("quick-obody");
			}
			// RaceMenu's Sculpt acts on the player only: over an NPC it is not
			// drawn, never refused in silence.
			if (Common::NpcMode()) {
				return;
			}
			IG::SameLine(0.0f, Theme::Px(4.0f));
			const bool sculpt = IG::Button("Sculpt###quick-sculpt");
			Rect("quick-sculpt");
			IG::SetItemTooltip("%s", "Opens RaceMenu's Sculpt (F4 comes back)");
			if (sculpt) {
				spdlog::info("[smf] view: quick sculpt - show-racemenu for sculpt");
				Send("show-racemenu", { { "for", "sculpt" } });
			}
		}

		// The small panel: the category's title, the finder, the sister
		// sections as chips and the one shown (belt.js apply()). All, a search
		// and Changed show every section at once (wide). Presets and Settings
		// are drawn by their own code.
		void DrawPanel(const std::vector<Region>& a_all)
		{
			const bool belt = g_cat == kCatAll || (g_cat >= 0 && g_cat < Groups::kBelt);
			const bool filtering = Filtering();
			const bool wide = belt && (g_cat == kCatAll || filtering);
			Theme::SectionTitle(CategoryName(g_cat));
			if (g_helloed && !g_compatible) {
				IG::TextColored(Theme::Color::Bad(), "This view and the DLL speak different protocol versions.");
			}
			if (!belt) {
				IG::Separator();
				if (g_cat == Groups::kSettings) {
					DrawSettings();
				} else {
					Presets::DrawSection();
				}
				return;
			}
			DrawSearchHead(a_all, wide);
			const Region* shown = nullptr;
			if (!wide) {
				const auto in = InGroup(a_all, g_cat);
				bool       there = false;
				for (const auto* r : in) {
					there = there || r->key == g_region;
				}
				if (!there) {
					g_region = KeptRegion(in, g_cat);
				}
				if (!g_region.empty()) {
					g_lastRegion[g_cat] = g_region;
				}
				DrawRegionChips(in);
				for (const auto* r : in) {
					shown = r->key == g_region ? r : shown;
				}
			}
			IG::Separator();
			IG::BeginChild("##region");
			Theme::Body();
			if (filtering) {
				DrawResults(a_all, Find());
			} else if (g_cat == kCatAll) {
				DrawAll(a_all);
			} else if (shown) {
				Theme::Group(shown->title.c_str());
				DrawRegion(*shown, false);
			} else {
				IG::TextDisabled("Reading RaceMenu's sliders...");
			}
			IG::EndChild();
		}

		// stage.js pointerdown: what a press with this button and these keys
		// drags. a_button: 0 left, 1 right.
		Drag PickDrag(int a_button, bool a_shift, bool a_ctrl)
		{
			if (!g_stage.ready || !g_stageVisible) {
				return Drag::kNone;
			}
			if (g_stage.npc) {
				return a_button == 0 ? Drag::kTurn : Drag::kLift;
			}
			if (Control::CompareOn() && a_shift && !a_ctrl) {
				return a_button == 0 ? Drag::kCopy : Drag::kCopyMove;
			}
			if (!g_stage.free) {
				return a_button == 0 && !a_ctrl ? Drag::kTurn : Drag::kNone;
			}
			if (a_button == 1) {
				return Drag::kLift;
			}
			return a_ctrl ? Drag::kTilt : Drag::kTurn;
		}

		const char* DragName(Drag a_d)
		{
			switch (a_d) {
			case Drag::kTurn:
				return "turn";
			case Drag::kLift:
				return "lift";
			case Drag::kTilt:
				return "tilt";
			case Drag::kCopy:
				return "copy";
			case Drag::kCopyMove:
				return "copy-move";
			default:
				return "none";
			}
		}

		void DragStart(int a_button, bool a_shift, bool a_ctrl, bool a_fromGame)
		{
			const Drag d = PickDrag(a_button, a_shift, a_ctrl);
			if (d == Drag::kNone) {
				return;
			}
			g_drag = d;
			g_dragButton = a_button;
			g_dragFromGame = a_fromGame;
			g_dragSent = Clock::now();
			++g_drags;
			if (a_fromGame) {
				++g_gameDrags;
			}
			spdlog::info("[smf] view: stage drag {} (button {}, shift {}, ctrl {}, from {})", DragName(d), a_button, a_shift,
				a_ctrl, a_fromGame ? "the game's input" : "the window");
		}

		// stage.js pointermove: pixels into what the drag moves (move, moveCopy,
		// moveCopyPlace), gathered until the next send.
		void DragMove(float a_dx, float a_dy)
		{
			switch (g_drag) {
			case Drag::kTurn:
				g_accTurn += a_dx * kTurnPerPx;
				break;
			case Drag::kLift:
				// the view moves with the cursor, so the camera the other way (E4, Fase 6.5)
				g_accLift += a_dy * kLiftPerPx;
				if (!g_stage.npc) {
					g_accPan += -a_dx * kPanPerPx;
				}
				break;
			case Drag::kTilt:
				// with the lock on the DLL holds the head's height by tilt, so a hand tilt would be taken back
				if (g_stage.tilt && !g_stage.lock) {
					g_accTilt += -a_dy * kTiltPerPx;
				}
				break;
			case Drag::kCopy:
				// the copy's angle is the other way round on screen from the character's
				g_accCopyTurn -= a_dx * kTurnPerPx;
				break;
			case Drag::kCopyMove:
				g_accAcross += a_dx * kPanPerPx;
				g_accDepth += -a_dy * kPanPerPx;
				break;
			default:
				break;
			}
		}

		// stage.js flush: one message of each kind that moved.
		void DragFlush()
		{
			if (g_accCopyTurn != 0.0f) {
				Send("compare-turn", { { "deg", (std::clamp)(g_accCopyTurn, -180.0f, 180.0f) } });
				g_accCopyTurn = 0.0f;
			}
			if (g_accAcross != 0.0f || g_accDepth != 0.0f) {
				Send("compare-move", { { "across", g_accAcross }, { "depth", g_accDepth } });
				g_accAcross = g_accDepth = 0.0f;
			}
			json m = json::object();
			const std::pair<const char*, float*> keys[] = { { "turn", &g_accTurn }, { "lift", &g_accLift },
				{ "pan", &g_accPan }, { "tilt", &g_accTilt } };
			for (const auto& [k, v] : keys) {
				if (*v != 0.0f) {
					m[k] = *v;
					*v = 0.0f;
				}
			}
			if (!m.empty()) {
				Send("stage-move", m);
			}
			g_dragSent = Clock::now();
		}

		void DragTick(bool a_up)
		{
			if (a_up || Clock::now() - g_dragSent >= kSendEvery) {
				DragFlush();
			}
			if (a_up) {
				g_drag = Drag::kNone;
			}
		}

		// The wheel in the stage: the distance in free, RaceMenu's zoom in
		// standard (one toggle per gesture: its notches arrive over several
		// frames, and the swap takes longer than that; D290).
		void Wheel(float a_notches)
		{
			if (a_notches == 0.0f || !g_stage.ready || !g_stageVisible) {
				return;
			}
			++g_wheels;
			if (g_stage.free) {
				Send("stage-move", { { "distance", -a_notches * kDistanceStep } });
				return;
			}
			const auto now = Clock::now();
			if (now - g_wheelZoomAt >= std::chrono::milliseconds(450)) {
				Send("stage-zoom", { { "from", "wheel" } });
				++g_zooms;
			}
			g_wheelZoomAt = now;
		}

		bool KeyHeld(int a_vk)
		{
			return (::GetAsyncKeyState(a_vk) & 0x8000) != 0;
		}

		// The stage's drags and wheel (D310). Under "all" the window holds the
		// input and the stage reads ImGui; under "hybrid" a press outside the
		// windows goes to the game, and the stage reads what the backend's
		// input sink heard - the owner stays the game (D291).
		void StageInput(IG::ImGuiIO* a_io, bool a_holds)
		{
			const int dx = g_gmDx.exchange(0);
			const int dy = g_gmDy.exchange(0);
			const int down = g_gmDown.exchange(0);
			const int up = g_gmUp.exchange(0);
			const int wheel = g_gmWheel.exchange(0);
			if (g_hybrid) {
				if (g_drag != Drag::kNone && !g_dragFromGame) {
					// a drag the window started, ended by the form changing under it
					DragTick(true);
				}
				// The window takes the input a few frames after the cursor gets to
				// it: a press in between is the game's, on a window of the view
				// (D448).
				const bool onView = g_gmOver;
				if (g_drag == Drag::kNone && (down & 3) != 0 && !onView) {
					DragStart((down & 1) ? 0 : 1, KeyHeld(VK_SHIFT), KeyHeld(VK_CONTROL), true);
				}
				if (g_drag != Drag::kNone) {
					DragMove(static_cast<float>(dx), static_cast<float>(dy));
					DragTick((up & (1 << g_dragButton)) != 0);
				}
				if (!onView) {
					Wheel(static_cast<float>(wheel));
				}
				return;
			}
			if (!a_holds) {
				if (g_drag != Drag::kNone) {
					DragTick(true);
				}
				return;
			}
			// Without the last two, the answer is no while a control is held or a
			// list is open, and the press on a slider was the stage's too (D448).
			const bool over = IG::IsWindowHovered(IG::ImGuiHoveredFlags_AnyWindow | IG::ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
			                                      IG::ImGuiHoveredFlags_AllowWhenBlockedByPopup);
			g_press.Frame(over, IG::IsMouseClicked(0) || IG::IsMouseClicked(1), IG::IsMouseDown(0) || IG::IsMouseDown(1));
			if (g_drag == Drag::kNone && g_press.Starts()) {
				for (int b = 0; b < 2; ++b) {
					if (IG::IsMouseClicked(b)) {
						DragStart(b, a_io->KeyShift, a_io->KeyCtrl, false);
						break;
					}
				}
			}
			if (g_drag != Drag::kNone) {
				DragMove(a_io->MouseDelta.x, a_io->MouseDelta.y);
				DragTick(!IG::IsMouseDown(g_dragButton));
			}
			if (g_press.Wheel()) {
				Wheel(a_io->MouseWheel);
			}
		}

		// Where the character view is: the stage, beside the small panel and
		// over the belt (stage.js's frame), in shares of the screen's width.
		void StageFrame(IG::ImGuiIO* a_io, float a_left, float a_right)
		{
			const float dw = a_io->DisplaySize.x;
			if (dw <= 0.0f) {
				return;
			}
			const float left = (std::clamp)(a_left / dw, 0.0f, 0.9f);
			const float right = (std::clamp)(a_right / dw, left + 0.1f, 1.0f);
			if (g_frameRight >= 0.0f && std::abs(right - g_frameRight) < 0.002f && std::abs(left - g_frameLeft) < 0.002f) {
				return;
			}
			g_frameLeft = left;
			g_frameRight = right;
			Send("stage-frame", { { "on", true }, { "left", left }, { "right", right } });
		}

		std::string BoxText(const Box& a_b)
		{
			return fmt::format("{} {:.0f},{:.0f},{:.0f},{:.0f}", a_b.name, a_b.x0, a_b.y0, a_b.x1, a_b.y1);
		}

		Box WindowBox(const char* a_name)
		{
			const auto pos = IG::GetWindowPos();
			const auto size = IG::GetWindowSize();
			return Box{ a_name, pos.x, pos.y, pos.x + size.x, pos.y + size.y };
		}

		constexpr IG::ImGuiWindowFlags kFixed = IG::ImGuiWindowFlags_NoTitleBar | IG::ImGuiWindowFlags_NoResize |
		                                        IG::ImGuiWindowFlags_NoMove | IG::ImGuiWindowFlags_NoCollapse |
		                                        IG::ImGuiWindowFlags_NoSavedSettings;
	}

	namespace Common
	{
		bool NpcMode()
		{
			return g_npcOn;
		}

		bool ShapeLocked()
		{
			return g_npc.on && !g_npc.shape;
		}

		Greyed::Greyed(bool a_on) :
			_on(a_on)
		{
			if (_on) {
				IG::BeginDisabled(true);
			}
		}

		Greyed::~Greyed()
		{
			if (_on) {
				IG::EndDisabled();
			}
		}

		void LayoutSoon()
		{
			g_layoutSoon = 3;
		}

		void RowBegin(std::string_view a_id)
		{
			const float avail = IG::GetContentRegionAvail().x;
			if (const auto it = g_rowWidth.find(std::string(a_id)); it != g_rowWidth.end() && it->second < avail) {
				IG::SetCursorPosX(IG::GetCursorPosX() + std::floor((avail - it->second) * 0.5f));
			}
			g_rowLeft = IG::GetCursorScreenPos().x;
		}

		void RowEnd(std::string_view a_id)
		{
			g_rowWidth[std::string(a_id)] = IG::GetItemRectMax().x - g_rowLeft;
		}

		void ArrowUsed()
		{
			g_arrowUsed = true;
		}

		void Rect(std::string_view a_name)
		{
			if (!IG::IsItemVisible()) {
				return;
			}
			const auto a = IG::GetItemRectMin();
			const auto b = IG::GetItemRectMax();
			if (b.y > g_clipBottom && !g_inPopup) {
				return;
			}
			g_layout.push_back(fmt::format("{} {:.0f},{:.0f},{:.0f},{:.0f}", a_name, a.x, a.y, b.x, b.y));
		}

		void Popup(const char* a_name)
		{
			if (IG::IsWindowAppearing()) {
				LayoutSoon();
			}
			g_popup = WindowBox(a_name);
			g_havePopup = true;
			g_inPopup = true;
		}

		void PopupEnd()
		{
			g_inPopup = false;
		}

		void Send(std::string_view a_type, json a_data)
		{
			Face::Sent(a_type);
			json m = { { "v", Bridge::kProtocolVersion }, { "type", a_type }, { "data", std::move(a_data) } };
			std::lock_guard l(g_outMx);
			g_out.push_back(m.dump());
			++g_sent;
		}

		std::string Lower(std::string a_s)
		{
			std::transform(a_s.begin(), a_s.end(), a_s.begin(),
				[](unsigned char c) { return static_cast<char>(c < 0x80 ? std::tolower(c) : c); });
			return a_s;
		}

		bool Chip(const char* a_label, bool a_on)
		{
			return ChipDraw(a_label, a_on);
		}
	}

	void Receive(const char* a_text)
	{
		if (!a_text) {
			return;
		}
		const auto m = json::parse(a_text, nullptr, false);
		if (m.is_discarded() || !m.is_object()) {
			return;
		}
		const auto type = m.value("type", std::string());
		const auto data = m.contains("data") ? m["data"] : json::object();
		std::lock_guard l(g_mx);
		++g_received;
		if (type == "hello") {
			g_helloed = true;
			g_dll = data.value("dll", std::string("?"));
			g_compatible = data.value("compatible", true);
		} else if (type == "npc-state") {
			const std::string was = g_npc.on ? g_npc.ref : std::string();
			g_npc = NpcView{};
			g_npc.on = data.value("on", false);
			g_npc.name = data.value("name", std::string());
			g_npc.ref = data.value("ref", std::string());
			g_npc.generic = data.value("generic", false);
			g_npc.sharedFace = data.value("sharedFace", false);
			g_npc.shape = data.value("shape", true);
			g_npc.shapeWhy = data.value("shapeWhy", std::string());
			g_npcOn = g_npc.on;
			// Another character: the next list makes new rows, so what a row
			// started from is this one's value.
			if ((g_npc.on ? g_npc.ref : std::string()) != was) {
				g_signature = {};
				for (auto& s : g_sliders) {
					s.hasInitial = s.has;
					s.initial = s.v;
				}
			}
			spdlog::info("[smf] view: npc mode {} {} {}", g_npc.on, g_npc.name, g_npc.ref);
			Common::LayoutSoon();
		} else if (type == "npc-refused") {
			g_npc.note = "Not available for this character (" + data.value("type", std::string("?")) + ").";
		} else if (type == "settings") {
			Presets::OnSettings(data);
			const bool hybrid = data.value("smfInput", std::string("hybrid")) == "hybrid";
			if (hybrid != g_hybrid) {
				spdlog::info("[smf] view: input form {}", hybrid ? "hybrid" : "all");
			}
			g_hybrid = hybrid;
			// The page's own size (--panel-scale, 0.8 to 2.5); 1 when the settings do not carry it.
			const auto  sc = data.find("panelScale");
			const float scale = sc != data.end() && sc->is_number() ? sc->get<float>() : 1.0f;
			g_scaleShown = scale;
			if (std::abs(scale - Theme::Scale()) > 0.001f || !g_scaleHeard) {
				g_scaleHeard = true;
				Theme::SetScale(scale);
				spdlog::info("[smf] view: panel scale {:.2f} (settings: {})", Theme::Scale(),
					sc != data.end() ? sc->dump() : std::string("no panelScale"));
				Common::LayoutSoon();
			}
		} else if (type == "visibility") {
			const bool v = data.value("visible", false);
			if (v && !g_visible) {
				g_frameLeft = -1.0f;
				g_frameRight = -1.0f;
				AskAll();
			}
			if (!v && g_visible) {
				// history.js: nothing undoes across the panel being hidden
				History::Clear("the panel was hidden");
			}
			g_visible = v;
		} else if (type == "card") {
			const bool on = data.value("on", false);
			if (on && !g_card) {
				g_cardFrames = 0;
			}
			g_card = on;
			if (data.contains("key") && data["key"].is_string()) {
				g_cardKey = data["key"].get<std::string>();
			}
		} else if (type == "sliders") {
			OnSliders(data);
			if (g_visible && ++g_slidersSinceShown > 1 && g_slidersReady) {
				AskLookAfterFilm("sliders", g_sliders.size());
			}
		} else if (type == "slider-values") {
			if (data.contains("values") && data["values"].is_object()) {
				for (const auto& [k, v] : data["values"].items()) {
					if (const auto it = g_byKey.find(k); it != g_byKey.end()) {
						SetValue(g_sliders[it->second], v);
					}
				}
			}
		} else if (type == "racemenu-categories") {
			++g_categoriesSinceShown;
			if (data.value("ready", false) && data.contains("entries") && data["entries"].is_array()) {
				g_categories = data["entries"];
				BuildDoors();
				if (g_visible && g_categoriesSinceShown > 1) {
					AskLookAfterFilm("RaceMenu categories", g_categories.size());
				}
			}
		} else if (type == "stage") {
			const auto num = [](const json& a_o, const char* a_k) {
				const auto it = a_o.is_object() ? a_o.find(a_k) : a_o.end();
				return it != a_o.end() && it->is_number() ? it->get<double>() : 0.0;
			};
			const auto flag = [&data](const char* a_k, bool a_fallback) {
				const auto it = data.is_object() ? data.find(a_k) : data.end();
				return it != data.end() && it->is_boolean() ? it->get<bool>() : a_fallback;
			};
			auto&      s = g_stage;
			const auto shape = std::make_tuple(s.ready, s.npc, s.free, s.forced, s.lock, s.tilt);
			s.ready = flag("ready", false);
			s.why = data.value("why", std::string());
			s.npc = flag("npc", false);
			s.free = flag("free", false);
			s.forced = flag("forced", false);
			s.lock = flag("lock", true);
			s.tilt = flag("tilt", false);
			s.turn = num(data, "turn");
			s.distance = num(data, "distance");
			s.lift = num(data, "lift");
			s.pan = num(data, "pan");
			s.tiltDeg = num(data, "tiltDeg");
			const json lim = data.contains("limits") ? data["limits"] : json::object();
			s.minDistance = num(lim, "minDistance");
			s.maxDistance = num(lim, "maxDistance");
			s.liftMin = num(lim, "liftMin");
			s.liftMax = num(lim, "liftMax");
			s.tiltMax = num(lim, "tiltMax");
			s.tuning = data.contains("tuning") ? data["tuning"] : json();
			s.tuningDefaults = data.contains("tuningDefaults") ? data["tuningDefaults"] : json();
			if (shape != std::make_tuple(s.ready, s.npc, s.free, s.forced, s.lock, s.tilt)) {
				Common::LayoutSoon();
			}
		} else if (type == "stage-visible") {
			g_stageVisible = data.value("on", true);
		} else if (type == "actor-key") {
			OnKey(g_actorKey, data);
		} else if (type == "npc-key") {
			OnKey(g_npcKey, data);
		} else if (type == "key-lalt") {
			LeftAlt("the game's input");
		} else if (!ActorView::Receive(type, data) && !Control::Receive(type, data) && !Face::Receive(type, data) &&
				   !Skin::Receive(type, data) && !Presets::Receive(type, data)) {
			++g_ignored;
		}
		// A list stamp is answered within seconds (Core/ListSig.cpp); the
		// answer must not wait for the window to draw again.
		Flush();
	}

	void Open()
	{
		{
			std::lock_guard l(g_mx);
			g_helloAskedAt = Clock::now();
			BuildDoors();
		}
		Send("hello",{ { "page", fmt::format("smf-view {}", Version::kString) }, { "protocol", Bridge::kProtocolVersion } });
		AskAll();
		// Asked once, as the page does when it mounts: the DLL sends the list
		// and the name again each time the panel comes on screen.
		Presets::Ask();
		Flush();
	}

	Frame Draw(bool a_holds)
	{
		Frame f;
		auto* io = IG::GetIO();
		if (!io) {
			return f;
		}
		std::lock_guard l(g_mx);
		if (ActorView::Active()) {
			// The actor panel (1.7 E9) is the only thing on screen.
			return ActorView::Draw(a_holds);
		}
		if (g_card) {
			// RaceMenu's film is in front and has the mouse: what the game's
			// input heard meanwhile is RaceMenu's, not a drag for the stage.
			g_gmDx = 0;
			g_gmDy = 0;
			g_gmDown = 0;
			g_gmUp = 0;
			g_gmWheel = 0;
			if (g_drag != Drag::kNone) {
				DragTick(true);
			}
			DrawCard(io, a_holds);
			return f;
		}
		// The press, as an edge of the key or of the Alt modifier (the
		// framework may feed only the modifier); AltGr is Ctrl + Alt and is
		// not LAlt.
		{
			static bool s_alt = false;
			const bool  alt = IG::IsKeyDown(IG::ImGuiKey_LeftAlt) || (io->KeyAlt && !io->KeyCtrl);
			if (a_holds && alt && !s_alt && !CapturingKey()) {
				LeftAlt("ImGui");
			}
			s_alt = alt;
		}
		if (!g_visible) {
			return f;
		}

		// The frame of the web panel (D119, panel.css): the belt along the
		// bottom, the small panel over its first column, the stage in the rest
		// of the screen with its bar at the bottom. Fixed windows - no title,
		// no moving, no resizing - and the screen between them is the game's.
		const float dw = io->DisplaySize.x;
		const float dh = io->DisplaySize.y;
		// The fixed windows in whole pixels: ImGui truncates a window's position
		// and size, so a belt 57.6 px tall (scale 1.2) ended at 1439 and the
		// last line of the screen - where a thrown cursor stops - was in no
		// window (D319).
		const float gap = Theme::Px(8.0f);                                            // --gap
		const float beltH = std::round(Theme::Px(48.0f));                             // --belt-height
		const float col = std::round((std::min)(Theme::Px(430.0f), dw * 0.34f));      // --panel-col
		const float panelH = std::round((std::min)(dh * 0.64f, dh - beltH - gap));    // --panel-tall, the panel always open
		const float beltY = dh - beltH;
		const bool  open = g_cat != kCatNone;
		// .stage: the open small panel takes its width off the stage
		const float stageL = (open ? col : 0.0f) + 2.0f * gap;
		const float stageT = 2.0f * gap;
		const float stageR = dw - 2.0f * gap;
		const float stageB = beltY - 2.0f * gap;
		const auto  border = IG::ColorConvertFloat4ToU32(Theme::Color::PanelBorder());
		g_layout.clear();
		g_havePopup = false;
		g_navFocused = Section::kNone;
		const auto regions = Regions();

		// The stage: a frame only (.stage), on the background list - under every window.
		if (g_stageVisible) {
			IG::ImDrawListManager::AddRect(IG::GetBackgroundDrawList(), IG::ImVec2{ stageL, stageT },
				IG::ImVec2{ stageR, stageB }, IG::ColorConvertFloat4ToU32(Theme::Color::StageBorder()), 6.0f, 0, 1.0f);
		}

		// The small panel, only while a category is open (.belt-panel).
		Box panelBox{ "window", 0.0f, 0.0f, 0.0f, 0.0f };
		if (open) {
			const Theme::Scope theme(Theme::Kind::kPanel);
			IG::SetNextWindowPos(IG::ImVec2{ 0.0f, beltY - panelH }, IG::ImGuiCond_Always);
			IG::SetNextWindowSize(IG::ImVec2{ col, panelH }, IG::ImGuiCond_Always);
			IG::Begin("##lifecast-panel", nullptr, kFixed | IG::ImGuiWindowFlags_NoScrollbar | IG::ImGuiWindowFlags_NoScrollWithMouse);
			NoteFocus(Section::kPanel);
			Theme::Body();
			Theme::LogWindow(Theme::Kind::kPanel);
			f.boxes[f.count++] = WindowBox("panel");
			panelBox = f.boxes[0];
			g_clipBottom = f.boxes[0].y1;
			auto* dl = IG::GetWindowDrawList();
			const auto& b = f.boxes[0];
			// .belt-panel: border on top and on the right
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ b.x0, b.y0 + 0.5f }, IG::ImVec2{ b.x1, b.y0 + 0.5f }, border, 1.0f);
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ b.x1 - 0.5f, b.y0 }, IG::ImVec2{ b.x1 - 0.5f, b.y1 }, border, 1.0f);

			DrawPanel(regions);
			IG::End();
		}

		// The belt: header (the title, as wide as the panel), the categories,
		// the name and Finish (D129), the footer.
		{
			const Theme::Scope theme(Theme::Kind::kBelt);
			IG::SetNextWindowPos(IG::ImVec2{ 0.0f, beltY }, IG::ImGuiCond_Always);
			IG::SetNextWindowSize(IG::ImVec2{ dw, beltH }, IG::ImGuiCond_Always);
			IG::Begin("##lifecast-belt", nullptr, kFixed | IG::ImGuiWindowFlags_NoScrollbar | IG::ImGuiWindowFlags_NoScrollWithMouse);
			NoteFocus(Section::kBelt);
			Theme::Body(13.0f);  // .belt-cat
			Theme::LogWindow(Theme::Kind::kBelt);
			f.boxes[f.count++] = WindowBox("belt");
			const auto& b = f.boxes[f.count - 1];
			g_clipBottom = b.y1;
			auto* dl = IG::GetWindowDrawList();
			const float pad = gap * 1.5f;
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ b.x0, b.y0 + 0.5f }, IG::ImVec2{ b.x1, b.y0 + 0.5f }, border, 1.0f);
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ col - 0.5f, b.y0 }, IG::ImVec2{ col - 0.5f, b.y1 }, border, 1.0f);

			// .panel-header: the title
			IG::SetCursorScreenPos(IG::ImVec2{ pad, beltY + (beltH - Theme::Px(22.0f)) * 0.5f });
			Theme::Title("Lifecast");

			// .belt-cats
			const float rowY = beltY + (beltH - IG::GetFrameHeight()) * 0.5f;
			IG::SetCursorScreenPos(IG::ImVec2{ col + pad, rowY });
			DrawCategories(regions);
			DrawQuick(regions);
			const float catsEnd = IG::GetItemRectMax().x + pad;
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ catsEnd - 0.5f, b.y0 }, IG::ImVec2{ catsEnd - 0.5f, b.y1 }, border, 1.0f);

			// .panel-footer: the input form (D291), Settings (D132) and the way
			// back to RaceMenu.
			const auto* style = IG::GetStyle();
			const float radio = IG::GetFrameHeight() + style->ItemInnerSpacing.x;
			const float settingsW = IG::CalcTextSize("Settings").x + style->FramePadding.x * 2.0f;
			const float footW = IG::CalcTextSize("Input").x + radio * 2.0f + IG::CalcTextSize("All").x +
			                    IG::CalcTextSize("Hybrid").x + settingsW + IG::CalcTextSize("F4  RaceMenu").x +
			                    style->ItemSpacing.x * 5.0f;
			const float footX = dw - footW - pad;
			IG::ImDrawListManager::AddLine(dl, IG::ImVec2{ footX - pad + 0.5f, b.y0 }, IG::ImVec2{ footX - pad + 0.5f, b.y1 }, border,
				1.0f);
			// .belt-actions: the name and Finish (finish.js), between the categories and the footer
			IG::SetCursorScreenPos(IG::ImVec2{ catsEnd + pad, rowY });
			if (g_npc.on) {
				DrawNpcBar();
			} else {
				Presets::DrawFinish((std::max)(footX - pad - catsEnd - 2.0f * pad, 0.0f));
			}
			IG::SetCursorScreenPos(IG::ImVec2{ footX, rowY });
			const bool hybrid = g_hybrid;
			IG::AlignTextToFramePadding();
			IG::TextDisabled("Input");
			IG::SameLine();
			if (IG::RadioButton("All##input", !hybrid) && hybrid) {
				Send("settings-set", { { "key", "smfInput" }, { "value", "all" } });
			}
			Rect("input-all");
			IG::SameLine();
			if (IG::RadioButton("Hybrid##input", hybrid) && !hybrid) {
				Send("settings-set", { { "key", "smfInput" }, { "value", "hybrid" } });
			}
			Rect("input-hybrid");
			IG::SameLine();
			std::string bridge;
			const bool  trouble = BridgeTrouble(bridge);
			if (trouble) {
				IG::PushStyleColor(IG::ImGuiCol_Text, Theme::Color::Bad());
			}
			const bool settingsHit = IG::Button("Settings###settings-button");
			if (trouble) {
				IG::PopStyleColor();
				IG::SetItemTooltip("Bridge: %s", bridge.c_str());
			}
			Rect("settings-button");
			if (settingsHit) {
				OpenSettings();
			}
			if (!g_npc.on) {
				IG::SameLine();
				IG::TextDisabled("F4  RaceMenu");
			}
			IG::End();
		}

		// The stage bar (.stage-bar): centred at the bottom of the stage.
		{
			const Theme::Scope theme(Theme::Kind::kStageBar);
			IG::SetNextWindowPos(IG::ImVec2{ (stageL + stageR) * 0.5f, stageB - gap }, IG::ImGuiCond_Always,
				IG::ImVec2{ 0.5f, 1.0f });
			IG::Begin("##lifecast-stagebar", nullptr, kFixed | IG::ImGuiWindowFlags_AlwaysAutoResize | IG::ImGuiWindowFlags_NoScrollbar);
			NoteFocus(Section::kStage);
			Theme::Body(12.0f);  // .panel-button
			Theme::LogWindow(Theme::Kind::kStageBar);
			f.boxes[f.count++] = WindowBox("stagebar");
			g_clipBottom = f.boxes[f.count - 1].y1;
			DrawStage();
			IG::End();
		}
		if (g_havePopup) {
			f.boxes[f.count++] = g_popup;
		}

		f.wantText = io->WantTextInput;
		f.drawn = true;
		NavBridge(io, open);
		// undokeys.js: Ctrl+Z, Ctrl+Y, Ctrl+Shift+Z - the text fields keep theirs
		// captured keys are not undo: the field form reads them and does nothing
		History::Keys(io->WantTextInput || CapturingKey());
		const int first = open ? 1 : 0;
		g_lastLayout = open ? fmt::format("window {:.0f},{:.0f},{:.0f},{:.0f}", panelBox.x0, panelBox.y0, panelBox.x1, panelBox.y1) :
		                      std::string("window none");
		g_lastLayout += fmt::format("; {}; {}; stage {:.0f},{:.0f},{:.0f},{:.0f}", BoxText(f.boxes[first]),
			BoxText(f.boxes[first + 1]), stageL, stageT, stageR, stageB);
		if (g_havePopup) {
			g_lastLayout += "; " + BoxText(g_popup);
		}
		for (const auto& e : g_layout) {
			g_lastLayout += "; " + e;
		}
		if (g_layoutSoon > 0 && --g_layoutSoon == 0) {
			spdlog::info("[smf] view layout: {}", g_lastLayout);
		}

		StageInput(io, a_holds);
		StageFrame(io, stageL, stageR);
		if (g_needDrawn) {
			SendDrawn();
		}
		return f;
	}

	void Flush()
	{
		std::vector<std::string> out;
		{
			std::lock_guard l(g_outMx);
			out.swap(g_out);
		}
		if (out.empty()) {
			return;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			spdlog::warn("[smf] view: no task interface - {} message(s) dropped", out.size());
			return;
		}
		tasks->AddTask([out = std::move(out)]() {
			for (const auto& t : out) {
				Bridge::Receive(t.c_str(), 1, false);
			}
		});
	}

	void GameMouseButton(std::uint32_t a_id, bool a_down)
	{
		if (a_id == 8 || a_id == 9) {
			if (a_down) {
				g_gmWheel += a_id == 8 ? 1 : -1;
			}
			return;
		}
		if (a_id > 1) {
			return;
		}
		(a_down ? g_gmDown : g_gmUp) |= 1 << a_id;
	}

	void GameMouseMove(int a_dx, int a_dy)
	{
		g_gmDx += a_dx;
		g_gmDy += a_dy;
	}

	void GameCursorOver(bool a_over)
	{
		g_gmOver = a_over;
	}

	bool Hybrid()
	{
		// The actor panel opens in the world, where RaceMenu's cursor does
		// not move: it holds the input as a whole (the "all" form).
		return g_hybrid && !ActorView::Active();
	}

	bool Card()
	{
		std::lock_guard l(g_mx);
		return g_card;
	}

	void LogState(const char* a_what)
	{
		std::lock_guard l(g_mx);
		spdlog::info("[smf] view {}: visible {}, card {}, form {}, sliders {} from {} tabs in {} sections (ready {}), stage ready {} free {} "
					 "turn {:.1f} distance {:.1f}, zoom asked {} | received {}, not drawn {}, sent {}",
			a_what, g_visible, g_card, g_hybrid ? "hybrid" : "all", g_sliders.size(), g_tabs.size(), g_film.size(), g_slidersReady,
			g_stage.ready, g_stage.free, g_stage.turn, g_stage.distance, g_zooms, g_received, g_ignored, g_sent);
		spdlog::info("[smf] view {}: category {}, region {}", a_what, CategoryName(g_cat),
			g_cat == kCatNone || g_cat == kCatAll ? "-" : g_region.empty() ? "none" : g_region);
		spdlog::info("[smf] view stage ({}): ready {}, free {}, forced {}, lock {}, tilt {} ({:.1f} deg), turn {:.1f}, "
					 "distance {:.1f}, lift {:.1f}, pan {:.1f}, visible {}, {} drag(s) ({} from the game's input), {} wheel(s)",
			a_what, g_stage.ready, g_stage.free, g_stage.forced, g_stage.lock, g_stage.tilt, g_stage.tiltDeg, g_stage.turn,
			g_stage.distance, g_stage.lift, g_stage.pan, g_stageVisible, g_drags, g_gameDrags, g_wheels);
		ActorView::LogState(a_what);
		Control::LogState(a_what);
		Face::LogState(a_what);
		Skin::LogState(a_what);
		Presets::LogState(a_what);
		History::LogState(a_what);
		spdlog::info("[smf] view layout: {}", g_lastLayout.empty() ? std::string("not drawn yet") : g_lastLayout);
		spdlog::info("[smf] view nav ({}): {} crossing(s) between windows, focused {}", a_what, g_navCrossings,
			SectionName(g_navFocused));
	}
}
