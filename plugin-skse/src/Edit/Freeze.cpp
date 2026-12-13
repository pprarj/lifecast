// Freeze.cpp
// Lifecast

#include "Edit/Freeze.h"
#include "Edit/EditedActor.h"
#include "Edit/MotionWatch.h"

#include "Edit/Session.h"
#include "Panel/Bridge.h"

namespace Lifecast::Edit::Freeze
{
	namespace
	{
		using BoolFlags = RE::Actor::BOOL_FLAGS;
		using CharFlags = RE::CHARACTER_FLAGS;

		// How often the pinned blink timer is written again, while frozen.
		// Chosen, not measured to be the loosest that works.
		constexpr auto kPinGap = std::chrono::milliseconds(250);

		struct Saved
		{
			bool  graphUpdate = false;
			bool  aiEnabled = false;
			bool  notPushable = false;
			bool  recordHits = false;
			bool  hitFlags = false;
			bool  haveController = false;
			bool  haveFace = false;
			float blinkTimer = 0.0f;
		};

		bool                                  g_on = false;
		Saved                                 g_saved;
		std::chrono::steady_clock::time_point g_lastPin{};
		bool                                  g_posing = false;  // an NPC was asked to play one and not to stop

		// An NPC (D449). The editor pauses the game, and the engine then moves
		// the player alone: an NPC stands as the menu found them, with nothing
		// of ours on. Loose, their animation is stepped from here, frame by
		// frame; still again, the steps stop and the pose stays.
		struct Loose
		{
			bool                                  on = false;
			bool                                  cannot = false;  // they were let loose and did not move: until the editor closes
			std::chrono::steady_clock::time_point since{};
			std::chrono::steady_clock::time_point last{};
			RE::NiPoint3                          place;
			RE::NiPoint3                          angle;
			std::uint32_t                         steps = 0;
			std::uint32_t                         putBack = 0;
			float                                 blink = 0.0f;
			float                                 faceTime = 0.0f;
			float                                 faceBefore = 0.0f;  // the face's own clock, given back when they are still again
			bool                                  haveFace = false;
			MotionWatch                           watch;
		};
		Loose            g_loose;
		std::atomic_bool g_stepQueued = false;

		// A long frame is one step of this much at the most.
		constexpr float kLongestStep = 0.1f;

		// Event name, label. Every entry was played on the player: the graph
		// answered true AND the character really moved. An event that answers
		// true and moves nothing is worse than one that is absent.
		struct PoseEntry
		{
			const char* event;
			const char* label;
		};
		constexpr PoseEntry kPoses[] = {
			{ "IdleWarmHands", "Warm hands" },
			{ "IdleCiceroDance1", "Dance 1" },
			{ "IdleCiceroDance2", "Dance 2" },
			{ "IdleCiceroDance3", "Dance 3" },
			{ "IdleLaugh", "Laugh" },
			{ "IdleCivilWarCheer", "Cheer" },
			{ "IdleApplaud2", "Applaud" },
			{ "IdleExamine", "Examine" },
			{ "IdleStudy", "Study" },
			{ "IdleLookFar", "Look far" },
			{ "IdleSurrender", "Surrender" },
			{ "IdlePray", "Pray" },
			{ "IdleBracedPain", "Braced" },
			{ "IdleSilentBow", "Silent bow" },
		};

		void PushFreeze(const char* a_why)
		{
			const bool npc = EditedActor::IsNpc();
			const bool on = npc ? !g_loose.on : g_on;
			const bool still = npc && g_loose.cannot;
			spdlog::info("[freeze] {}: on = {}{}", a_why, on, still ? ", and nothing here moves this character: the controls are put away" : "");
			Panel::Bridge::Send("freeze", { { "on", on }, { "still", still } });
		}

		void PinBlink(RE::Actor* a_actor)
		{
			if (auto* face = a_actor->GetFaceGenAnimationData()) {
				face->eyesBlinkingTimer = (std::numeric_limits<float>::max)();
			}
		}

		void Engage(RE::Actor* a_actor)
		{
			auto& flags = a_actor->GetActorRuntimeData().boolFlags;
			g_saved = {};

			// 1. save
			g_saved.graphUpdate = flags.all(BoolFlags::kShouldAnimGraphUpdate);
			g_saved.aiEnabled = a_actor->IsAIEnabled();
			auto* controller = a_actor->GetCharController();
			if (controller) {
				g_saved.haveController = true;
				g_saved.notPushable = controller->flags.all(CharFlags::kNotPushable);
				g_saved.recordHits = controller->flags.all(CharFlags::kRecordHits);
				g_saved.hitFlags = controller->flags.all(CharFlags::kHitFlags);
			}
			auto* face = a_actor->GetFaceGenAnimationData();
			if (face) {
				g_saved.haveFace = true;
				g_saved.blinkTimer = face->eyesBlinkingTimer;
			}

			// 2. the graph stops updating
			flags.reset(BoolFlags::kShouldAnimGraphUpdate);

			// 3. the controller
			if (controller) {
				controller->flags.set(CharFlags::kNotPushable);
				controller->flags.reset(CharFlags::kRecordHits, CharFlags::kHitFlags);
			}

			// 4. AI off, 5. stop moving
			a_actor->EnableAI(false);
			a_actor->StopMoving(1.0f);

			// 6. the face (7. is OnTick, which pins it again)
			PinBlink(a_actor);
			g_lastPin = std::chrono::steady_clock::now();

			spdlog::info("[freeze] engaged: saved graphUpdate {} ai {} controller {} (notPushable {} recordHits {} hitFlags {}) "
						 "face {} (blinkTimer {})",
				g_saved.graphUpdate, g_saved.aiEnabled, g_saved.haveController, g_saved.notPushable, g_saved.recordHits,
				g_saved.hitFlags, g_saved.haveFace, g_saved.blinkTimer);
		}

		void Disengage(RE::Actor* a_actor)
		{
			auto& flags = a_actor->GetActorRuntimeData().boolFlags;
			// Each flag goes back only if it was set before.
			if (g_saved.graphUpdate) {
				flags.set(BoolFlags::kShouldAnimGraphUpdate);
			}
			if (g_saved.haveController) {
				if (auto* controller = a_actor->GetCharController()) {
					// notPushable was turned ON by us: back off unless it was on.
					if (!g_saved.notPushable) {
						controller->flags.reset(CharFlags::kNotPushable);
					}
					if (g_saved.recordHits) {
						controller->flags.set(CharFlags::kRecordHits);
					}
					if (g_saved.hitFlags) {
						controller->flags.set(CharFlags::kHitFlags);
					}
				}
			}
			a_actor->EnableAI(g_saved.aiEnabled);
			if (g_saved.haveFace) {
				if (auto* face = a_actor->GetFaceGenAnimationData()) {
					face->eyesBlinkingTimer = g_saved.blinkTimer;
				}
			}
			spdlog::info("[freeze] released");
		}

		float BlinkTimer(RE::Actor* a_actor)
		{
			auto* face = a_actor->GetFaceGenAnimationData();
			return face ? face->eyesBlinkingTimer : 0.0f;
		}

		MotionWatch::Bones WatchedBones(RE::NiAVObject* a_root)
		{
			static const RE::BSFixedString names[MotionWatch::kBones] = { "NPC R Hand [RHnd]", "NPC L Hand [LHnd]", "NPC Head [Head]" };
			MotionWatch::Bones             out{};
			for (std::size_t i = 0; i < MotionWatch::kBones; ++i) {
				if (auto* bone = a_root->GetObjectByName(names[i])) {
					const auto& r = bone->world.rotate.entry;
					out[i] = { r[0][1], r[1][2], r[2][0] };
				}
			}
			return out;
		}

		void SetLoose(bool a_on, const char* a_why)
		{
			if (a_on == g_loose.on) {
				return;
			}
			auto* actor = EditedActor::Get();
			if (a_on) {
				if (!actor || !actor->Is3DLoaded() || g_loose.cannot) {
					spdlog::warn("[freeze] {}: {} is not let loose - {}", a_why, EditedActor::Who(actor),
						g_loose.cannot ? "nothing moved the last time" : "not loaded");
					PushFreeze(a_why);
					return;
				}
				g_loose = {};
				g_loose.on = true;
				g_loose.since = g_loose.last = std::chrono::steady_clock::now();
				g_loose.place = actor->GetPosition();
				g_loose.angle = actor->GetAngle();
				g_loose.blink = BlinkTimer(actor);
				if (auto* face = actor->GetFaceNodeSkinned()) {
					g_loose.faceBefore = face->GetRuntimeData().lastTime;
					g_loose.haveFace = true;
				}
				spdlog::info("[freeze] {} is let loose at ({:.2f}, {:.2f}, {:.2f}), AI {}, graph update {}", EditedActor::Who(actor),
					g_loose.place.x, g_loose.place.y, g_loose.place.z, actor->IsAIEnabled(),
					actor->GetActorRuntimeData().boolFlags.all(BoolFlags::kShouldAnimGraphUpdate));
			} else {
				g_loose.on = false;
				// The game's clock stood while ours ran: a face left ahead of it
				// would wait for it to catch up.
				if (auto* face = g_loose.haveFace && actor && actor->Is3DLoaded() ? actor->GetFaceNodeSkinned() : nullptr) {
					face->GetRuntimeData().lastTime = g_loose.faceBefore;
				}
				spdlog::info("[freeze] {} is still again: {} step(s) in {} ms, {} of {} frames watched moved, put back in place {} time(s), "
							 "face clock {:.2f}, blink timer {:.2f} -> {:.2f}",
					EditedActor::Who(actor), g_loose.steps,
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_loose.since).count(),
					g_loose.watch.Moved(), g_loose.watch.Frames(), g_loose.putBack, g_loose.faceTime, g_loose.blink,
					actor ? BlinkTimer(actor) : 0.0f);
			}
			PushFreeze(a_why);
		}

		// One step of an NPC let loose. A task of the game thread.
		void Step()
		{
			g_stepQueued = false;
			if (!g_loose.on) {
				return;
			}
			auto* actor = EditedActor::IsNpc() ? EditedActor::Get() : nullptr;
			if (!actor || !actor->Is3DLoaded() || !actor->Get3D(false)) {
				g_loose.last = std::chrono::steady_clock::now();  // their body is being made again
				return;
			}
			const auto  now = std::chrono::steady_clock::now();
			const float passed = std::chrono::duration<float>(now - g_loose.last).count();
			if (passed < 0.001f) {
				return;
			}
			g_loose.last = now;
			const float delta = (std::min)(passed, kLongestStep);

			// The mark that the graph may move is put back as it was: what the
			// engine thinks of this character does not change.
			auto&      flags = actor->GetActorRuntimeData().boolFlags;
			const bool marked = flags.all(BoolFlags::kShouldAnimGraphUpdate);
			flags.set(BoolFlags::kShouldAnimGraphUpdate);
			actor->UpdateAnimation(delta);
			if (!marked) {
				flags.reset(BoolFlags::kShouldAnimGraphUpdate);
			}
			++g_loose.steps;

			// They move where they stand.
			if (actor->GetPosition().GetDistance(g_loose.place) > 0.01f) {
				static_cast<RE::TESObjectREFR*>(actor)->SetPosition(g_loose.place);
				++g_loose.putBack;
			}
			if (std::abs(actor->GetAngle().z - g_loose.angle.z) > 0.001f) {
				actor->SetAngle(g_loose.angle);
				++g_loose.putBack;
			}

			// The graph writes the bones where they hang; what is drawn is the
			// tree under the root, which the paused game does not work out again
			// for an NPC. The face keeps its own clock, and goes on from it.
			auto* root = actor->Get3D(false);
			if (!root) {
				return;
			}
			if (auto* face = actor->GetFaceNodeSkinned()) {
				g_loose.faceTime = face->GetRuntimeData().lastTime + delta;
			} else {
				g_loose.faceTime += delta;
			}
			RE::NiUpdateData data{ g_loose.faceTime, RE::NiUpdateData::Flag::kDirty };
			root->Update(data);

			switch (g_loose.watch.See(WatchedBones(root), delta)) {
			case MotionWatch::Answer::kMoves:
				spdlog::info("[freeze] {} moves: a bone turned in {} of {} frames; face clock {:.2f}, blink timer {:.2f} -> {:.2f}",
					EditedActor::Who(actor), g_loose.watch.Moved(), g_loose.watch.Frames(), g_loose.faceTime, g_loose.blink, BlinkTimer(actor));
				break;
			case MotionWatch::Answer::kStill:
				spdlog::warn("[freeze] {} does NOT move: a bone turned in {} of {} frames", EditedActor::Who(actor),
					g_loose.watch.Moved(), g_loose.watch.Frames());
				g_loose.cannot = true;
				g_posing = false;
				SetLoose(false, "let loose, and nothing moved");
				Panel::Bridge::Send("pose",
					{ { "event", "" }, { "accepted", false }, { "why", "This character cannot be moved while the editor is open." } });
				break;
			default:
				break;
			}
		}

		void SetFreeze(bool a_on, const char* a_why)
		{
			auto* player = EditedActor::Get();
			if (!player || a_on == g_on) {
				return;
			}
			if (a_on) {
				Engage(player);
			} else {
				Disengage(player);
			}
			g_on = a_on;
			PushFreeze(a_why);
		}

		void OnFreezeGet(const nlohmann::json&) { PushFreeze("the page asked"); }

		void OnFreezeSet(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen()) {
				spdlog::warn("[freeze] freeze-set with the RaceSex Menu closed - ignored");
				return;
			}
			if (!a_data.is_object() || !a_data.contains("on") || !a_data["on"].is_boolean()) {
				spdlog::warn("[freeze] freeze-set without a boolean \"on\" - ignored");
				return;
			}
			if (EditedActor::IsNpc()) {
				SetLoose(!a_data["on"].get<bool>(), "after freeze-set");
				return;
			}
			SetFreeze(a_data["on"].get<bool>(), "after freeze-set");
		}

		void OnPoseList(const nlohmann::json&)
		{
			nlohmann::json list = nlohmann::json::array();
			for (const auto& pose : kPoses) {
				list.push_back({ { "event", pose.event }, { "label", pose.label } });
			}
			Panel::Bridge::Send("poses", { { "poses", list } });
		}

		void OnPosePlay(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen()) {
				spdlog::warn("[freeze] pose-play with the RaceSex Menu closed - ignored");
				return;
			}
			if (!a_data.is_object() || !a_data.contains("event") || !a_data["event"].is_string()) {
				spdlog::warn("[freeze] pose-play without a string \"event\" - ignored");
				return;
			}
			const std::string asked = a_data["event"].get<std::string>();
			std::string       event = asked;
			if (event.empty()) {
				event = "IdleForceDefaultState";   // stop: the vanilla event
			} else {
				bool known = false;
				for (const auto& pose : kPoses) {
					known = known || event == pose.event;
				}
				if (!known) {
					spdlog::warn("[freeze] pose-play with an event not in the list: {} - ignored", event);
					return;
				}
			}
			auto* player = EditedActor::Get();
			if (!player) {
				return;
			}
			// A graph that is not updating does not move: undo first.
			const bool npc = EditedActor::IsNpc();
			if (!npc) {
				SetFreeze(false, "before a pose");
			}
			const bool accepted = player->NotifyAnimationGraph(RE::BSFixedString(event.c_str()));
			spdlog::info("[freeze] pose {} on {}: graph answered {}", event, EditedActor::Who(player), accepted);
			if (npc && accepted && (g_posing || !asked.empty())) {
				SetLoose(true, "for a pose");  // or the graph never gets to it
			}
			g_posing = npc && (asked.empty() ? g_posing && !accepted : g_posing || accepted);
			Panel::Bridge::Send("pose",
				{ { "event", asked }, { "accepted", accepted },
					{ "why", accepted ? "" : "The character cannot play this one." } });
		}

		void OnTick()
		{
			Frame();
			if (!g_on) {
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now - g_lastPin < kPinGap) {
				return;
			}
			if (auto* player = EditedActor::Get()) {
				PinBlink(player);
			}
			g_lastPin = now;
		}

		void OnOpened()
		{
			g_posing = false;
			g_loose = {};
			PushFreeze("menu opened");
		}

		void OnClosed()
		{
			if (g_on) {
				SetFreeze(false, "the RaceSex Menu closed while frozen");
			}
			SetLoose(false, "the RaceSex Menu closed");
			// The player's next step ends a pose; a character goes on with it
			// for as long as she is left alone.
			if (g_posing) {
				if (auto* actor = EditedActor::Get()) {
					const bool accepted = actor->NotifyAnimationGraph("IdleForceDefaultState");
					spdlog::info("[freeze] the pose on {} was stopped: graph answered {}", EditedActor::Who(actor), accepted);
				}
				g_posing = false;
			}
		}

		bool g_installed = false;
	}

	void Frame()
	{
		if (!g_loose.on || g_stepQueued.exchange(true)) {
			return;
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask(&Step);
		} else {
			g_stepQueued = false;
		}
	}

	void Release(const char* a_why)
	{
		SetLoose(false, a_why);
		if (g_on) {
			SetFreeze(false, a_why);
		}
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		Session::OnTick(&OnTick);
		Session::OnMenuOpened(&OnOpened);
		Session::OnMenuClosed(&OnClosed);
		Panel::Bridge::On("freeze-get", &OnFreezeGet);
		Panel::Bridge::On("freeze-set", &OnFreezeSet);
		Panel::Bridge::On("pose-list", &OnPoseList);
		Panel::Bridge::On("pose-play", &OnPosePlay);
		g_installed = true;
		spdlog::info("[freeze] installed");
	}
}
