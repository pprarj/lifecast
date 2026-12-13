// Npc.cpp
// Lifecast

#include "Edit/Npc.h"
#include "Edit/EditedActor.h"
#include "Edit/NpcBody.h"
#include "Edit/NpcFace.h"
#include "Edit/NpcProtocol.h"
#include "Edit/NpcSave.h"
#include "Edit/NpcSnapshot.h"

#include "Core/Settings.h"
#include "Core/SkeeLink.h"
#include "Edit/Appearance.h"
#include "Edit/Session.h"
#include "Panel/ActorKey.h"
#include "Panel/ActorProtocol.h"
#include "Panel/Bridge.h"
#include "Panel/Panel.h"
#include "Panel/Stage.h"
#include "Panel/Switcher.h"

namespace Lifecast::Edit::Npc
{
	namespace
	{
		using json = nlohmann::json;
		using Clock = std::chrono::steady_clock;
		namespace Proto = NpcProtocol;

		// How long the editor may take to open after it was asked for, before
		// the NPC is let go of and the next open is the player's again.
		constexpr auto kOpenGiveUp = std::chrono::seconds(6);

		// The camera is aimed once the menu has settled its own camera, and
		// then held: looked at every kHoldEvery and put back if anything moved
		// it (E25).
		constexpr auto kAimAfter = std::chrono::milliseconds(400);
		constexpr auto kHoldEvery = std::chrono::milliseconds(100);

		// The gate (A11). One bit per capability the mode needs.
		constexpr std::uint32_t kGatePreset = 1u << 0;  // SKEE's preset interface
		constexpr std::uint32_t kGateNeeded = kGatePreset;

		enum class State
		{
			kIdle,
			kOpening,    // asked for; the menu is not open yet
			kOpen,       // the menu is open over the NPC
			kCancelling,
			kFinishing,
		};

		const char* StateName(State a_s)
		{
			switch (a_s) {
			case State::kIdle: return "idle";
			case State::kOpening: return "opening";
			case State::kOpen: return "open";
			case State::kCancelling: return "cancelling";
			case State::kFinishing: return "finishing";
			}
			return "?";
		}

		// ---- the player ------------------------------------------------------------

		// The menu is opened over the player, and an NPC session must leave the
		// player as it was: copied when the NPC is asked for, compared field by
		// field when the menu is up, before the first edit and at close.
		struct PlayerCopy
		{
			NpcSnapshot   base;
			std::uint32_t race{ 0 };
			std::uint32_t sex{ 0 };
			std::uint32_t tints{ 0 };
		};

		PlayerCopy CopyPlayer()
		{
			PlayerCopy c;
			auto*      player = RE::PlayerCharacter::GetSingleton();
			auto*      base = player ? player->GetActorBase() : nullptr;
			if (!base) {
				return c;
			}
			c.base = NpcSnapshot::Capture(base);
			c.race = base->GetRace() ? base->GetRace()->GetFormID() : 0;
			c.sex = static_cast<std::uint32_t>(base->GetSex());
			c.tints = static_cast<std::uint32_t>(base->tintLayers ? base->tintLayers->size() : 0);
			return c;
		}

		std::string PartIds(const std::vector<RE::BGSHeadPart*>& a_list, const std::vector<RE::BGSHeadPart*>& a_but)
		{
			std::string out;
			for (const auto* p : a_list) {
				if (std::find(a_but.begin(), a_but.end(), p) == a_but.end()) {
					out += std::format("{}{:08X}", out.empty() ? "" : " ", p ? p->GetFormID() : 0u);
				}
			}
			return out.empty() ? "none" : out;
		}

		// One line per field that changed, and the total.
		void ComparePlayer(const PlayerCopy& a_was, const char* a_when)
		{
			const PlayerCopy now = CopyPlayer();
			int              changed = 0;
			const auto       say = [&](const std::string& a_field, const auto& a_old, const auto& a_new) {
				if (a_old != a_new) {
					++changed;
					spdlog::info("[npc] player: {} {} -> {} ({})", a_field, a_old, a_new, a_when);
				}
			};
			const auto& o = a_was.base;
			const auto& n = now.base;
			const auto  rgb = [](const RE::Color& a_c) { return std::format("{:02X}{:02X}{:02X}", a_c.red, a_c.green, a_c.blue); };
			const auto  id = [](const RE::TESForm* a_f) { return std::format("{:08X}", a_f ? a_f->GetFormID() : 0u); };
			say("race", std::format("{:08X}", a_was.race), std::format("{:08X}", now.race));
			say("sex", a_was.sex, now.sex);
			say("tint layers", a_was.tints, now.tints);
			for (std::size_t i = 0; i < o.morphs.size(); ++i) {
				say(std::format("face morph {}", i), o.morphs[i], n.morphs[i]);
			}
			for (std::size_t i = 0; i < o.parts.size(); ++i) {
				say(std::format("face type {}", i), o.parts[i], n.parts[i]);
			}
			say("weight", o.weight, n.weight);
			say("height", o.height, n.height);
			say("hair colour form", id(o.hairColor), id(n.hairColor));
			say("hair colour", rgb(o.hairRgb), rgb(n.hairRgb));
			say("complexion", id(o.faceDetails), id(n.faceDetails));
			say("skin tone", rgb(o.bodyTint), rgb(n.bodyTint));
			auto a = o.heads;
			auto b = n.heads;
			std::sort(a.begin(), a.end());
			std::sort(b.begin(), b.end());
			bool order = false;
			if (a != b) {
				++changed;
				spdlog::info("[npc] player: head parts {} -> {}, gone: {}, new: {} ({})", a.size(), b.size(), PartIds(o.heads, n.heads),
					PartIds(n.heads, o.heads), a_when);
			} else if (o.heads != n.heads) {
				order = true;
				spdlog::info("[npc] player: the same {} head parts are listed in another order ({})", a.size(), a_when);
			}
			// The fourth byte of the skin tone is not a colour and nothing draws it.
			const bool alpha = o.bodyTint.alpha != n.bodyTint.alpha;
			if (alpha) {
				spdlog::info("[npc] player: unused byte of the skin tone {} -> {} ({})", o.bodyTint.alpha, n.bodyTint.alpha, a_when);
			}
			spdlog::info("[npc] player: {} - {}{}", a_when,
				changed ? std::format("DIFFERS in {} fields", changed) : std::string("equal"),
				order || alpha ? std::format(" (apart from{}{})", order ? " the order of the head parts" : "",
									 alpha ? (order ? " and the unused byte" : " the unused byte") : "") :
								 std::string());
		}

		// ---- state ---------------------------------------------------------------

		struct Run
		{
			State             state{ State::kIdle };
			RE::ActorHandle   actor;
			RE::TESNPC*       base{ nullptr };
			std::string       how;
			Clock::time_point askedAt{};
			Clock::time_point openedAt{};
			NpcSnapshot       before;          // the base as it was on open
			std::uint64_t     beforeHash{ 0 };
			PlayerCopy        player;          // the player before the menu opened
			Proto::Kind       kind{ Proto::Kind::kUnique };
			bool              sharedFace{ false };
			std::uint32_t     faceNpc{ 0 };
			bool              shapeMoves{ true };
			bool              aimed{ false };
			bool              redraw{ false };  // a preset was taken: its scales are drawn once the head is there
			Clock::time_point heldAt{};
		};

		Run           g;
		std::uint32_t g_known = 0;  // gate bits found at install / first use
		bool          g_gateLogged = false;
		std::uint32_t g_sessions = 0;

		RE::Actor* Actor()
		{
			auto a = g.actor.get();
			return a.get();
		}

		std::string NameOf(RE::TESObjectREFR* a_ref)
		{
			const char* n = a_ref ? a_ref->GetDisplayFullName() : nullptr;
			return n ? n : "";
		}

		bool ModeOn()
		{
			g_known = Core::SkeeLink::PresetReady() ? kGatePreset : 0;
			const bool on = Proto::ModeOn(g_known, kGateNeeded);
			if (!g_gateLogged) {
				g_gateLogged = true;
				spdlog::info("[npc] gate: preset interface {} - the NPC editor is {}", (g_known & kGatePreset) ? "found" : "MISSING",
					on ? "on" : "OFF (the whole mode is hidden)");
			}
			return on;
		}

		// The corner notification, through Papyrus Debug.Notification.
		void Notify(const std::string& a_text)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			auto*                                                    args = RE::MakeFunctionArguments(std::string(a_text));
			vm->DispatchStaticCall("Debug", "Notification", args, none);
		}

		bool GameMenuBusy()
		{
			auto* ui = RE::UI::GetSingleton();
			if (!ui) {
				return true;
			}
			return ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) || ui->IsMenuOpen(RE::Console::MENU_NAME) ||
			       ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) || ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) ||
			       ui->IsMenuOpen(RE::TweenMenu::MENU_NAME) || ui->IsMenuOpen(RE::MapMenu::MENU_NAME) ||
			       ui->IsMenuOpen(RE::JournalMenu::MENU_NAME) || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		void SendState(const char* a_why)
		{
			auto* actor = Actor();
			const bool on = g.state != State::kIdle && actor;
			json       data = { { "on", on } };
			if (on) {
				data["name"] = NameOf(actor);
				data["ref"] = std::format("{:08X}", actor->GetFormID());
				data["base"] = std::format("{:08X}", g.base ? g.base->GetFormID() : 0u);
				data["generic"] = g.kind == Proto::Kind::kGeneric;
				data["sharedFace"] = g.sharedFace;
				std::string why;
				g.shapeMoves = NpcFace::ShapeMoves(g.base, why);
				data["shape"] = g.shapeMoves;
				data["shapeWhy"] = why;
			}
			Panel::Bridge::Send("npc-state", data);
			spdlog::info("[npc] npc-state sent ({}): {}", a_why, data.dump());
		}

		void LetGo(const char* a_why)
		{
			spdlog::info("[npc] session #{} let go ({}): state {} rebuilds {} ({:.1f} ms in all)", g_sessions, a_why, StateName(g.state),
				NpcFace::Rebuilds(), NpcFace::RebuildMs());
			EditedActor::ClearNpc();
			g = Run{};
		}

		void CloseMenu()
		{
			if (auto* queue = RE::UIMessageQueue::GetSingleton()) {
				queue->AddMessage(RE::RaceSexMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			}
		}

		// ---- cancel ----------------------------------------------------------------

		class ClearDone : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit ClearDone(RE::ActorHandle a_actor) :
				_actor(a_actor) {}

			void operator()(RE::BSScript::Variable) override
			{
				auto actor = _actor.get();
				if (!actor) {
					spdlog::info("[npc] cancel: CharGen.ClearPreset returned; the NPC is gone");
					return;
				}
				// The base is back and the map is gone: the head is built again
				// from the game's own face (FaceGen).
				const auto t0 = Clock::now();
				actor->DoReset3D(true);
				spdlog::info("[npc] cancel: CharGen.ClearPreset returned; DoReset3D(true) on {:08X} took {:.2f} ms", actor->GetFormID(),
					std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			RE::ActorHandle _actor;
		};

		// Puts the base back and erases the map.
		void UndoFace(const char* a_why)
		{
			auto* actor = Actor();
			auto* base = actor ? actor->GetActorBase() : g.base;
			const bool clear = NpcFace::Cancel(actor, base, g.before);
			const std::uint64_t after = base ? NpcSnapshot::Capture(base).Hash() : 0;
			spdlog::info("[npc] cancel ({}): base {:08X} restored - copy {:016X} now {:016X} ({})", a_why, base ? base->GetFormID() : 0u,
				g.beforeHash, after, after == g.beforeHash ? "equal" : "DIFFERS");
			if (clear && NpcSave::Reapply(actor, base, "cancel: the face the save had")) {
				spdlog::info("[npc] cancel: the save had an edit of this base - put back instead of the package (E29)");
				return;
			}
			if (!clear) {
				spdlog::info("[npc] cancel: {}", NpcFace::Rebuilds() ? "the NPC keeps the face an earlier session finished" :
																	   "no rebuild this session - no map to erase, no rebuild");
				return;
			}
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !base) {
				spdlog::warn("[npc] cancel: no VM - the map stays until the game is closed");
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new ClearDone(g.actor));
			auto*                                                    args = RE::MakeFunctionArguments(static_cast<RE::TESNPC*>(base));
			const bool sent = vm->DispatchStaticCall("CharGen", "ClearPreset", args, callback);
			spdlog::info("[npc] cancel: CharGen.ClearPreset(base {:08X}) dispatched: {}", base->GetFormID(), sent);
		}

		// Everything as it was when the session opened. The menu is closed by
		// the caller (or is closing). The body goes first: what is loaded to put
		// the face back carries the body she has at that moment.
		void Undo(const char* a_why)
		{
			auto* actor = Actor();
			NpcBody::PutBack(actor, actor ? actor->GetActorBase() : nullptr);
			UndoFace(a_why);
			NpcBody::DropNewOverlays(actor);
		}

		void Cancel(const char* a_why)
		{
			if (g.state != State::kOpen) {
				return;
			}
			g.state = State::kCancelling;
			Undo(a_why);
			CloseMenu();
		}

		void Finish(const char* a_why)
		{
			if (g.state != State::kOpen) {
				spdlog::info("[npc] finish ({}) refused in state {}", a_why, StateName(g.state));
				return;
			}
			g.state = State::kFinishing;
			auto* base = g.base;
			NpcFace::Finished(base);
			// Who keeps what (D436): the face goes in Lifecast's own record, and
			// only when it was edited; the body is RaceMenu's to keep.
			const auto hash = base ? NpcSnapshot::Capture(base).Hash() : 0;
			const auto faces = NpcFace::FinishedBases();
			const bool face = hash != g.beforeHash || std::find(faces.begin(), faces.end(), base) != faces.end();
			spdlog::info("[npc] finish ({}): base {:08X} - face {}; body (scales, sliders, overlays) kept by RaceMenu in its own record, "
						 "what changed is in the [npc-body] line - copy {:016X} now {:016X}, rebuilds {}{}",
				a_why, base ? base->GetFormID() : 0u, face ? "edited, goes in Lifecast's record of the next save" : "not edited, no record of ours",
				g.beforeHash, hash, NpcFace::Rebuilds(), NpcFace::Busy() ? ", the head is still being compared and ends by itself" : "");
			CloseMenu();
		}

		// ---- opening ---------------------------------------------------------------

		void Open(RE::TESObjectREFR* a_ref, std::string_view a_how)
		{
			auto*                 actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
			auto*                 base = actor ? actor->GetActorBase() : nullptr;
			Proto::Facts          f;
			f.exists = actor != nullptr;
			f.isPlayer = actor && actor->IsPlayerRef();
			f.isChild = actor && actor->IsChild();
			f.has3D = actor && actor->Is3DLoaded();
			f.isDead = actor && actor->IsDead(false);
			f.inCombat = actor && actor->IsInCombat();
			f.hasBase = base && base->faceData;
			f.sessionOpen = g.state != State::kIdle;
			f.menuBusy = a_how == Proto::kByCrosshair && GameMenuBusy();
			const auto r = Proto::Judge(f, ModeOn());
			if (r != Proto::Refusal::kNone) {
				spdlog::info("[npc] open by {} refused: ref {:08X} \"{}\" - {}", a_how, a_ref ? a_ref->GetFormID() : 0u, NameOf(a_ref),
					Proto::Why(r));
				Notify(Proto::Why(r));
				if (a_how == Proto::kByConsole) {
					RE::ConsoleLog::GetSingleton()->Print(Proto::Why(r));
				}
				return;
			}

			if (NpcSave::PuttingBack(base)) {
				spdlog::info("[npc] open by {} refused: ref {:08X} - its saved face is being put back", a_how, actor->GetFormID());
				Notify("This character's face is still being put back. Try again in a moment.");
				return;
			}

			Proto::BaseFacts b;
			b.unique = base->IsUnique();
			b.dynamic = base->IsDynamicForm();
			auto* tpl = base->baseTemplateForm;
			b.hasTemplate = tpl != nullptr;
			b.templateIsLeveled = tpl && tpl->GetFormType() == RE::FormType::LeveledNPC;
			b.sharedFace = base->faceNPC && base->faceNPC != base;

			g = Run{};
			++g_sessions;
			g.state = State::kOpening;
			g.actor = actor->GetHandle();
			g.base = base;
			g.how = std::string(a_how);
			g.askedAt = Clock::now();
			NpcFace::Opened(actor, base);  // first: it ends what an earlier session left under way
			NpcBody::Opened(actor, base);
			g.before = NpcSnapshot::Capture(base);
			g.beforeHash = g.before.Hash();
			g.player = CopyPlayer();
			g.kind = Proto::KindOf(b);
			g.sharedFace = b.sharedFace;
			g.faceNpc = b.sharedFace ? base->faceNPC->GetFormID() : 0;

			spdlog::info("[npc] session #{} open by {}: ref {:08X} \"{}\" base {:08X} {} (unique flag {}, runtime base {}, template {:08X}{}) "
						 "copy {:016X}",
				g_sessions, a_how, actor->GetFormID(), NameOf(actor), base->GetFormID(), Proto::KindName(g.kind), b.unique, b.dynamic,
				tpl ? tpl->GetFormID() : 0u, b.templateIsLeveled ? " leveled" : "", g.beforeHash);
			if (b.sharedFace) {
				spdlog::info("[npc] base {:08X} takes its face from base {:08X} (faceNPC): only the actor's own base is edited; the head "
							 "the game builds from FaceGen may still follow {:08X}",
					base->GetFormID(), g.faceNpc, g.faceNpc);
			}

			EditedActor::SetNpc(actor);
			Panel::Switcher::OpenEditorSoon(a_how == Proto::kByCrosshair ? "npc by crosshair" :
			                                a_how == Proto::kByConsole   ? "npc by console" :
			                                                               "npc by console selection");
		}

		// The menu other than the console that has the keyboard, "the game is
		// paused" when it is by something else, or nothing.
		std::string_view OtherMenuBusy(bool a_consoleOpen)
		{
			auto* ui = RE::UI::GetSingleton();
			if (!ui) {
				return "no interface yet";
			}
			for (const std::string_view name : { RE::RaceSexMenu::MENU_NAME, RE::DialogueMenu::MENU_NAME, RE::InventoryMenu::MENU_NAME,
					 RE::TweenMenu::MENU_NAME, RE::MapMenu::MENU_NAME, RE::JournalMenu::MENU_NAME, RE::LoadingMenu::MENU_NAME }) {
				if (ui->IsMenuOpen(name)) {
					return name;
				}
			}
			return ui->GameIsPaused() && !a_consoleOpen ? std::string_view("the game is paused") : std::string_view();
		}

		// D391, D440: the key opens the character under the crosshair; with the
		// console open, the one selected in it. Game thread.
		void OpenByKey()
		{
			auto*      ui = RE::UI::GetSingleton();
			const bool consoleOpen = ui && ui->IsMenuOpen(RE::Console::MENU_NAME);
			auto       selected = RE::Console::GetSelectedRef();
			auto*      selRef = selected.get();
			const bool selActor = selRef && selRef->As<RE::Actor>() != nullptr;
			const auto source = Proto::PickSource(consoleOpen, selRef != nullptr, selActor);
			const auto busy = OtherMenuBusy(consoleOpen);
			if (!Proto::KeyMayAct(consoleOpen, !busy.empty(), source)) {
				// Never in silence (D436): a key that does nothing reads as broken.
				spdlog::info("[npc] key ignored: {}", busy.empty() ? std::string("the console is open and no character is selected in it") :
																	 std::format("a menu has the keyboard ({})", busy));
				const char* why = Proto::WhyKeyIgnored(!busy.empty());
				if (busy != RE::RaceSexMenu::MENU_NAME) {  // the editor is already in front of the player
					Notify(why);
				}
				if (consoleOpen) {
					RE::ConsoleLog::GetSingleton()->Print(why);
				}
				return;
			}
			RE::TESObjectREFR* ref = nullptr;
			RE::NiPointer<RE::TESObjectREFR> picked;
			if (source == Proto::Source::kConsoleSelection) {
				ref = selRef;
			} else if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
				picked = pick->GetActiveTarget().get();
				ref = picked.get();
			}
			spdlog::info("[npc] key: the NPC is looked for by {} - console selection {}{}, console {}", Proto::SourceName(source),
				selRef ? std::format("{:08X} \"{}\"", selRef->GetFormID(), NameOf(selRef)) : std::string("none"),
				selRef && !selActor ? " (not an actor)" : "", consoleOpen ? "open" : "closed");
			Open(ref, Proto::SourceName(source));
		}

		// ---- the key ------------------------------------------------------------------

		// Judged when the key goes down (D436): a release the game never hears,
		// Alt+Tab's, must not leave the key dead.
		Panel::ActorProtocol::ModifierHold g_mods;

		// The modifier keys the system says are down now, one bit each, in the
		// order of ActorProtocol::kModifierDiks.
		int SystemModifiers()
		{
			static constexpr int kVk[6] = { VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU };
			int                  out = 0;
			for (int i = 0; i < 6; ++i) {
				if (::GetAsyncKeyState(kVk[i]) & 0x8000) {
					out |= 1 << i;
				}
			}
			return out;
		}

		class KeySink : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static KeySink* GetSingleton()
			{
				static KeySink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				for (auto* e = a_event ? *a_event : nullptr; e; e = e->next) {
					if (e->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					auto* b = e->AsButtonEvent();
					if (!b) {
						continue;
					}
					const int  dik = static_cast<int>(b->GetIDCode());
					const bool pressed = b->IsPressed();
					if (const int bit = Panel::ActorProtocol::ModifierBit(dik)) {
						g_mods.Track(bit, pressed, SystemModifiers());
						continue;
					}
					if (!b->IsDown()) {
						continue;
					}
					const auto pair = Panel::ActorKey::CurrentNpc();
					if (dik != pair.key) {
						continue;
					}
					if (Panel::ActorKey::Capturing()) {
						spdlog::info("[npc] key ignored: Settings is listening for a new key, and this press is its answer");
						continue;
					}
					if (const int held = g_mods.Held(SystemModifiers()); held != pair.modifiers) {
						const auto other = Panel::ActorKey::Current();
						if (dik == other.key && held == other.modifiers) {
							continue;  // the actor panel's key: it was heard there, not ignored
						}
						spdlog::info("[npc] key ignored: held with modifiers {}, the key is set with {} (1 Shift, 2 Ctrl, 4 Alt)", held, pair.modifiers);
						if (auto* tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([text = Panel::ActorProtocol::KeyText(pair.key, pair.modifiers)]() {
								Notify(std::format("Lifecast: the key that edits a character is {}", text));
							});
						}
						continue;
					}
					auto* tasks = SKSE::GetTaskInterface();
					if (tasks) {
						tasks->AddTask([]() { OpenByKey(); });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// ---- the console command ------------------------------------------------------

		bool ConsoleCommand(const RE::SCRIPT_PARAMETER*, RE::SCRIPT_FUNCTION::ScriptData*, RE::TESObjectREFR* a_thisObj, RE::TESObjectREFR*,
			RE::Script*, RE::ScriptLocals*, double&, std::uint32_t&)
		{
			Open(a_thisObj, Proto::kByConsole);
			return true;
		}

		void HijackConsole()
		{
			static constexpr const char* kCandidates[] = { "TestLocalMap", "TestFadeNodes", "TestCode" };
			for (const char* name : kCandidates) {
				auto* cmd = RE::SCRIPT_FUNCTION::LocateConsoleCommand(name);
				if (!cmd) {
					continue;
				}
				cmd->functionName = "LifecastNpc";
				cmd->shortName = "lcnpc";
				cmd->helpString = "Opens the Lifecast editor over the selected character.";
				cmd->referenceFunction = true;
				cmd->numParams = 0;
				cmd->executeFunction = &ConsoleCommand;
				spdlog::info("[npc] console command \"lcnpc\" (LifecastNpc) takes over \"{}\"", name);
				return;
			}
			spdlog::warn("[npc] no console command could be taken over - only the key opens the NPC editor");
		}

		// ---- the menu --------------------------------------------------------------------

		void OnMenuOpened()
		{
			if (g.state == State::kOpening) {
				g.state = State::kOpen;
				g.openedAt = Clock::now();
				spdlog::info("[npc] the RaceSex Menu opened over the player for the NPC, {} ms after it was asked for",
					std::chrono::duration_cast<std::chrono::milliseconds>(g.openedAt - g.askedAt).count());
				ComparePlayer(g.player, "the menu opened");
				return;
			}
			if (EditedActor::IsNpc()) {
				spdlog::warn("[npc] the RaceSex Menu opened with an NPC set and no NPC open asked for - the player is edited");
				EditedActor::ClearNpc();
			}
		}

		void OnMenuClosed()
		{
			if (g.state == State::kIdle) {
				return;
			}
			if (g.state == State::kOpen) {
				// Closed by something other than the page's cancel or finish:
				// what was not finished is undone.
				g.state = State::kCancelling;
				Undo("the menu closed without finish");
			}
			if (g.state == State::kFinishing) {
				NpcFace::Finished(g.base);  // an edit made right before the finish is rebuilt as the menu closes
			}
			spdlog::info("[npc] the RaceSex Menu closed ({})", StateName(g.state));
			// Her clothes are on and her pose stopped by now: Undress and Freeze
			// hear of the close before this.
			NpcBody::Closed(Actor(), g.base, StateName(g.state));
			ComparePlayer(g.player, "the menu closed");
			Panel::Stage::ReleaseNpc("the menu closed");
			LetGo("menu closed");
			SendState("menu closed");
		}

		void OnPanelShown()
		{
			if (g.state == State::kIdle) {
				Panel::Bridge::Send("npc-state", { { "on", false } });
				return;
			}
			SendState("panel shown");
		}

		void OnTick()
		{
			if (NpcFace::Tick() && g.state == State::kOpen) {
				if (g.redraw) {
					g.redraw = false;
					NpcBody::Redraw(Actor(), "preset loaded");
				}
				Appearance::Refresh("the NPC's head was rebuilt");
				std::string why;
				if (NpcFace::ShapeMoves(g.base, why) != g.shapeMoves) {
					SendState("what the sliders can move changed");
				}
			}
			switch (g.state) {
			case State::kOpening:
				if (Clock::now() - g.askedAt > kOpenGiveUp) {
					spdlog::warn("[npc] the editor did not open within {} s - the NPC is let go of", kOpenGiveUp.count());
					LetGo("did not open");
				}
				break;
			case State::kOpen:
				if (!g.aimed) {
					if (Clock::now() - g.openedAt > kAimAfter) {
						g.aimed = true;
						g.heldAt = Clock::now();
						Panel::Stage::AimAtNpc(Actor());
						ComparePlayer(g.player, NpcFace::Rebuilds() ? "the menu settled, after an edit" : "the menu settled, before any edit");
					}
				} else if (Clock::now() - g.heldAt >= kHoldEvery) {
					g.heldAt = Clock::now();
					Panel::Stage::HoldNpc();
				}
				break;
			default:
				break;
			}
		}

		// ---- page messages ---------------------------------------------------------------

		void OnPageGet(const json&) { SendState("the page asked"); }

		void OnPageCancel(const json&)
		{
			spdlog::info("[npc] the page sent \"npc-cancel\" (the bar's Cancel)");
			Cancel("the page's cancel");
		}

		void OnPageFinish(const json&)
		{
			spdlog::info("[npc] the page sent \"npc-finish\" (the bar's Finish)");
			Finish("the page's finish");
		}

		// D416: what the page applied from "npc-state" - the mode, and whether
		// the bar and its two buttons are drawn in the window and reachable.
		void OnPageApplied(const json& a_data)
		{
			const auto flag = [&](const char* a_key) {
				return a_data.contains(a_key) && a_data[a_key].is_boolean() && a_data[a_key].get<bool>();
			};
			const auto text = [&](const char* a_key) {
				return a_data.contains(a_key) && a_data[a_key].is_string() ? a_data[a_key].get<std::string>() : std::string("?");
			};
			spdlog::info("[npc] the page applied ({}): mode {}, bar {}, Cancel {}, Finish {}, belt {}, tabs {} - session {}", text("why"),
				text("mode"), flag("bar") ? "shown" : "NOT shown", flag("cancel") ? "reachable" : "not reachable",
				flag("finish") ? "reachable" : "not reachable", flag("narrow") ? "narrow" : "wide", text("tabs"), Active() ? "over an NPC" : "none");
		}

		constexpr std::array<std::string_view, 16> kRefused{ "race-set", "sex-set", "race-preset-apply", "likeness-generate",
			"likeness-refine", "likeness-random", "likeness-next", "likeness-undo", "likeness-to-save", "compare-set", "compare-update",
			"compare-preview", "tint-set", "show-racemenu", "show-portraits", "finish" };
	}

	bool Active()
	{
		return g.state != State::kIdle;
	}

	bool Refuses(std::string_view a_type)
	{
		if (!Active()) {
			return false;
		}
		return std::find(kRefused.begin(), kRefused.end(), a_type) != kRefused.end();
	}

	void SayStateAgain(const char* a_why)
	{
		if (!Active() || std::string_view(Panel::BackendName()) == "smf") {
			return;
		}
		SendState(a_why);
	}

	void Rebuild(const char* a_why)
	{
		// kFinishing: the last edit before the finish, as the menu closes.
		if (g.state != State::kOpen && g.state != State::kFinishing) {
			return;
		}
		NpcFace::Rebuild(Actor(), g.base, g.before, a_why);
	}

	void TakePreset(NpcBodyData::Shape a_shape, std::string a_text, const char* a_why)
	{
		if (g.state == State::kOpen) {
			g.redraw = true;
			NpcFace::TakePreset(Actor(), g.base, g.before, std::move(a_shape), std::move(a_text), a_why);
		}
	}

	namespace
	{
		// D434: the VR DLL has no editor over an NPC. Nothing of it is put in:
		// no key, no console command, no session callback, no co-save record
		// (plugin.cpp). Active() stays false for good, and EditedActor is only
		// ever set by Open(), so every other file's question about an NPC is
		// answered "no" without touching this module.
		void InstallOff()
		{
			// The page asks for both when it attaches, before it knows it is in
			// VR. They are heard and not answered: no NPC, no key to show.
			Panel::Bridge::On("npc-get", [](const json&) {});
			Panel::Bridge::On("npc-key-get", [](const json&) {});
			spdlog::info("[npc] off in VR: no key, no console command, no save record");
		}

		void InstallOn()
		{
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				input->AddEventSink(KeySink::GetSingleton());
			} else {
				spdlog::warn("[npc] no input device manager - the NPC key is dead; the console command still opens the editor");
			}
			HijackConsole();
			Session::OnMenuOpened(&OnMenuOpened);
			Session::OnMenuClosed(&OnMenuClosed);
			Session::OnPanelShown(&OnPanelShown);
			Session::OnTick(&OnTick);
			NpcSave::Install();
			Panel::Bridge::On("npc-get", &OnPageGet);
			Panel::Bridge::On("npc-cancel", &OnPageCancel);
			Panel::Bridge::On("npc-finish", &OnPageFinish);
			Panel::Bridge::On("npc-applied", &OnPageApplied);
			spdlog::info("[npc] installed - key {} with modifiers {}, console \"lcnpc\"", Core::Settings::NpcEditorKey(),
				Core::Settings::NpcEditorModifiers());
		}
	}

	void Install()
	{
		static bool installed = false;
		if (installed) {
			return;
		}
		installed = true;
		if constexpr (Proto::kInThisDll) {
			InstallOn();
		} else {
			InstallOff();
		}
	}
}
