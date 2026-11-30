// ActorView.cpp
// Lifecast

#include "Panel/Smf/ActorView.h"

#include "Panel/ActorKey.h"
#include "Panel/ActorPanel.h"
#include "Panel/ActorProtocol.h"

#include "Panel/Smf/Common.h"
#include "Panel/Smf/Keys.h"
#include "Panel/Smf/Theme.h"

#include "SKSEMenuFramework/SKSEMenuFramework.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <vector>

namespace Lifecast::Panel::Smf::ActorView
{
	namespace
	{
		namespace IG = ImGuiMCP;
		using json = nlohmann::json;
		using Common::Rect;
		using Common::Send;

		struct Actor
		{
			std::string id;
			std::string name;
			bool        player = false;
			bool        ok = true;
			std::string why;
		};

		struct Named
		{
			std::string id;
			std::string name;
		};

		std::atomic_bool         g_active = false;
		// The open key must be seen up once after the view opens before a press of it closes it, so the
		// press that opened the panel can never close it (D343).
		std::atomic_bool g_keyReleased = false;
		// When the view went active (steady clock, ms): the press that opened the panel reaches ImGui a few
		// frames after the game's input sink took it (lc-17-e9c, boot C: opened, closed 118 ms later, D344).
		std::atomic<long long> g_activeAtMs{ 0 };
		constexpr long long    kNeverSeenDownMs = 1500;
		std::atomic_bool       g_keySeenDown = false;
		// How the close key was armed: true = by edge (down seen, then up), false = by the reserve.
		std::atomic_bool       g_armedByEdge = false;
		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
		// ImGui presses of the open key the log may still say for this opening: the proof of which keys the
		// window holds while the view is on, the open key only (D343).
		int g_sawBudget = 0;
		std::string              g_backend;
		std::string              g_pause;
		std::string              g_refusal;
		std::string              g_targetId;
		std::string              g_targetName;
		std::string              g_targetRace;
		bool                     g_female = false;
		bool                     g_haveTarget = false;
		std::vector<Actor>       g_actors;
		std::string              g_skinState = "default";
		std::string              g_skinId;
		std::vector<Named>       g_skins;
		bool                     g_bodyReady = false;
		std::string              g_bodyCurrent;
		std::vector<std::string> g_presets;
		bool                     g_resultOk = true;
		std::string              g_resultWhy;
		std::uint32_t            g_received = 0;
		std::uint32_t            g_drawn = 0;

		std::string Text(const json& a_data, const char* a_key)
		{
			const auto it = a_data.is_object() ? a_data.find(a_key) : a_data.end();
			return it != a_data.end() && it->is_string() ? it->get<std::string>() : std::string();
		}

		bool Flag(const json& a_data, const char* a_key, bool a_fallback)
		{
			const auto it = a_data.is_object() ? a_data.find(a_key) : a_data.end();
			return it != a_data.end() && it->is_boolean() ? it->get<bool>() : a_fallback;
		}

		void OnState(const json& a_data)
		{
			g_backend = Text(a_data, "backend");
			g_pause = Text(a_data, "pause");
			g_refusal = Text(a_data, "refusal");
			g_actors.clear();
			if (a_data.contains("actors") && a_data["actors"].is_array()) {
				for (const auto& a : a_data["actors"]) {
					g_actors.push_back({ Text(a, "id"), Text(a, "name"), Flag(a, "player", false), Flag(a, "ok", true), Text(a, "why") });
				}
			}
			g_haveTarget = a_data.contains("target") && a_data["target"].is_object();
			g_skins.clear();
			g_presets.clear();
			g_bodyReady = false;
			if (!g_haveTarget) {
				return;
			}
			const auto& t = a_data["target"];
			g_targetId = Text(t, "id");
			g_targetName = Text(t, "name");
			g_targetRace = Text(t, "race");
			g_female = Flag(t, "female", false);
			if (a_data.contains("skin") && a_data["skin"].is_object()) {
				const auto& s = a_data["skin"];
				g_skinState = Text(s, "state");
				g_skinId = Text(s, "id");
				if (s.contains("list") && s["list"].is_array()) {
					for (const auto& e : s["list"]) {
						g_skins.push_back({ Text(e, "id"), Text(e, "name") });
					}
				}
			}
			if (a_data.contains("body") && a_data["body"].is_object()) {
				const auto& b = a_data["body"];
				g_bodyReady = Flag(b, "ready", false);
				g_bodyCurrent = Text(b, "current");
				if (g_bodyReady && b.contains("presets") && b["presets"].is_array()) {
					for (const auto& p : b["presets"]) {
						if (p.is_string()) {
							g_presets.push_back(p.get<std::string>());
						}
					}
				}
			}
		}

		const char* SkinStateText()
		{
			if (g_skinState == "entry") {
				return "Skin: from the catalog";
			}
			if (g_skinState == "custom") {
				return "Skin: custom (not in the catalog)";
			}
			if (g_skinState == "no-skee") {
				return "Skin: not available (the skin system is not ready)";
			}
			return "Skin: the original";
		}
	}

	bool Receive(const std::string& a_type, const json& a_data)
	{
		if (a_type == "actor") {
			++g_received;
			if (Flag(a_data, "open", false)) {
				const bool wasActive = g_active;
				if (!wasActive) {
					spdlog::info("[smf] actor view: on");
				}
				g_active = true;
				if (!wasActive) {
					g_keyReleased = false;
					g_activeAtMs = NowMs();
					g_keySeenDown = false;
					g_sawBudget = 40;
				}
				OnState(a_data);
			}
		} else if (a_type == "actor-result") {
			g_resultOk = Flag(a_data, "ok", true);
			g_resultWhy = Text(a_data, "why");
		} else if (a_type == "actor-closed") {
			spdlog::info("[smf] actor view: off ({})", Text(a_data, "why"));
			g_active = false;
			g_haveTarget = false;
			g_resultWhy.clear();
		} else {
			return false;
		}
		return true;
	}

	bool Active()
	{
		return g_active;
	}

	Frame Draw(bool)
	{
		Frame f;
		auto* io = IG::GetIO();
		if (!io) {
			return f;
		}
		++g_drawn;

		// While this window holds the keyboard the game's input sink does not hear the open key
		// (lc-17-e9b, boot C: no press of it closed the panel), so the view reads it from ImGui, the
		// way the exit chord of the editor is read. It closes with exactly the chosen modifiers, as at the sink (D365).
		if (g_active) {
			// Only the open key is logged, never the other keys (no record of what is typed).
			const auto pair = Panel::ActorKey::Current();
			const int  held = (io->KeyShift ? ActorProtocol::kShift : 0) | (io->KeyCtrl ? ActorProtocol::kCtrl : 0) |
			                 (io->KeyAlt ? ActorProtocol::kAlt : 0);
			if (const int logKey = Keys::ImGuiKeyOf(pair.key); logKey && g_sawBudget > 0 &&
				IG::IsKeyPressed(static_cast<IG::ImGuiKey>(logKey), false)) {
				--g_sawBudget;
				spdlog::info("[smf] actor view: ImGui saw the open key pressed (shift {}, ctrl {}, alt {})", io->KeyShift ? 1 : 0,
					io->KeyCtrl ? 1 : 0, io->KeyAlt ? 1 : 0);
			}
			// By EDGE (D344). The press that opened the panel reaches ImGui some frames after the game's
			// sink took it (lc-17-e9c, boot C: ImGui read it 13 ms after `opened`; INFERRED cause: the
			// window's own message pump lags the game's input), so "not down" in the first frames does
			// not mean "released". The open key may close only after ImGui has seen it DOWN and then UP
			// since the view went on. Time is the reserve only: a press that ImGui never showed down
			// (so no `up` will come) is treated as already released after kNeverSeenDownMs.
			if (const int key = Keys::ImGuiKeyOf(pair.key)) {
				const bool down = IG::IsKeyDown(static_cast<IG::ImGuiKey>(key));
				if (down) {
					g_keySeenDown = true;
				} else if (!g_keyReleased && (g_keySeenDown || NowMs() - g_activeAtMs.load() >= kNeverSeenDownMs)) {
					g_keyReleased = true;
					g_armedByEdge = g_keySeenDown.load();
				}
				if (down && g_keyReleased && ActorProtocol::ModifiersMatch(held, pair.modifiers) &&
				    IG::IsKeyPressed(static_cast<IG::ImGuiKey>(key), false)) {
					g_keyReleased = false;
					spdlog::info("[smf] actor view: the open key read from ImGui - closing (by {})", g_armedByEdge.load() ? "edge" : "reserve");
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { Panel::ActorPanel::Close("the open key"); });
					}
				}
			}
		}
		const float dw = io->DisplaySize.x;
		const float dh = io->DisplaySize.y;
		const float gap = Theme::Px(8.0f);
		const float w = std::round((std::min)(Theme::Px(430.0f), dw * 0.34f));
		const float h = std::round(dh - 2.0f * gap);
		const Theme::Scope theme(Theme::Kind::kPanel);
		IG::SetNextWindowPos(IG::ImVec2{ gap, gap }, IG::ImGuiCond_Always);
		IG::SetNextWindowSize(IG::ImVec2{ w, h }, IG::ImGuiCond_Always);
		constexpr IG::ImGuiWindowFlags kFlags = IG::ImGuiWindowFlags_NoTitleBar | IG::ImGuiWindowFlags_NoResize |
		                                        IG::ImGuiWindowFlags_NoMove | IG::ImGuiWindowFlags_NoCollapse |
		                                        IG::ImGuiWindowFlags_NoSavedSettings;
		IG::Begin("##lifecast-actor", nullptr, kFlags);
		Theme::Body();
		{
			const auto pos = IG::GetWindowPos();
			const auto size = IG::GetWindowSize();
			f.boxes[f.count++] = Box{ "actor", pos.x, pos.y, pos.x + size.x, pos.y + size.y };
			f.drawn = true;
		}

		Theme::Title("Character");
		IG::SameLine();
		if (IG::Button("Close##actor-close")) {
			Send("actor-close");
		}
		Rect("actor-close");
		if (!g_refusal.empty()) {
			IG::TextColored(Theme::Color::Warn(), "%s", g_refusal.c_str());
			Rect("actor-refusal");
		}

		Theme::SectionTitle("Who");
		for (const auto& a : g_actors) {
			IG::PushID(a.id.c_str());
			const bool        selected = a.id == g_targetId;
			const std::string label = (a.name.empty() ? std::string("(no name)") : a.name) + (a.player ? " (you)" : "");
			IG::BeginDisabled(!a.ok);
			if (IG::Selectable(label.c_str(), selected) && !selected) {
				Send("actor-pick", { { "id", a.id } });
			}
			Rect("actor:" + a.id);
			IG::EndDisabled();
			if (!a.ok && !a.why.empty()) {
				IG::TextColored(Theme::Color::TextDim(), "%s", a.why.c_str());
			}
			IG::PopID();
		}

		if (g_haveTarget) {
			IG::TextColored(Theme::Color::TextDim(), "%s, %s", g_targetRace.c_str(), g_female ? "female" : "male");

			Theme::SectionTitle("Skin");
			IG::Text("%s", SkinStateText());
			const bool skeeOk = g_skinState != "no-skee";
			IG::BeginDisabled(!skeeOk || g_skinState == "default");
			if (IG::Button("Remove skin##actor-skin-remove")) {
				Send("actor-skin-remove");
			}
			Rect("actor-skin-remove");
			IG::EndDisabled();
			const float listH = g_bodyReady ? (std::max)(Theme::Px(80.0f), (h - Theme::Px(260.0f)) * 0.5f) :
			                                  (std::max)(Theme::Px(80.0f), h - Theme::Px(240.0f));
			if (IG::BeginChild("##actor-skins", IG::ImVec2{ 0.0f, listH }, 0, 0)) {
				for (const auto& s : g_skins) {
					IG::PushID(s.id.c_str());
					const bool on = g_skinState == "entry" && s.id == g_skinId;
					if (IG::Selectable(s.name.c_str(), on) && !on && skeeOk) {
						Send("actor-skin-set", { { "id", s.id } });
					}
					Rect("skin:" + s.id);
					IG::PopID();
				}
				if (g_skins.empty()) {
					IG::TextColored(Theme::Color::TextDim(), "No skin in the catalog fits this character.");
				}
			}
			IG::EndChild();

			// Without OBody the section does not exist (D007).
			if (g_bodyReady) {
				Theme::SectionTitle("Body");
				IG::Text("Body: %s", g_bodyCurrent.empty() ? "none" : g_bodyCurrent.c_str());
				if (IG::Button("Undo body##actor-body-undo")) {
					Send("actor-body-undo");
				}
				Rect("actor-body-undo");
				if (IG::BeginChild("##actor-bodies", IG::ImVec2{ 0.0f, Theme::Px(160.0f) }, 0, 0)) {
					for (const auto& p : g_presets) {
						IG::PushID(p.c_str());
						const bool on = p == g_bodyCurrent;
						if (IG::Selectable(p.c_str(), on) && !on) {
							Send("actor-body-set", { { "name", p } });
						}
						Rect("body:" + p);
						IG::PopID();
					}
				}
				IG::EndChild();
			}
		}

		if (!g_resultWhy.empty()) {
			IG::TextColored(g_resultOk ? Theme::Color::TextDim() : Theme::Color::Warn(), "%s", g_resultWhy.c_str());
			Rect("actor-result");
		}
		IG::End();
		return f;
	}

	void LogState(const char* a_what)
	{
		spdlog::info("[smf] actor view {}: active {}, target '{}' ({}), {} actor(s), {} skin(s), skin {} '{}', body ready {} '{}' "
					 "with {} preset(s), pause {}, received {}, drawn {}",
			a_what, g_active.load(), g_targetName, g_targetId, g_actors.size(), g_skins.size(), g_skinState, g_skinId, g_bodyReady,
			g_bodyCurrent, g_presets.size(), g_pause, g_received, g_drawn);
	}
}
