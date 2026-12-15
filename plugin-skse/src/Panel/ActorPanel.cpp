// ActorPanel.cpp
// Lifecast

#include "Panel/ActorPanel.h"
#include "Panel/Cursor.h"

#include <array>
#include <string>
#include <unordered_map>

#include "Core/ActorSkin.h"
#include "Core/ObodyLink.h"
#include "Core/SkinCatalog.h"
#include "Panel/ActorKey.h"
#include "Panel/ActorProtocol.h"
#include "Panel/Bridge.h"
#include "Panel/Panel.h"

#include <atomic>
#include <chrono>
#include <thread>

#include <Windows.h>

namespace Lifecast::Panel::ActorPanel
{
	namespace
	{
		namespace Proto = ActorProtocol;
		using json = nlohmann::json;
		using Clock = std::chrono::steady_clock;
		using BoolFlags = RE::Actor::BOOL_FLAGS;
		using CharFlags = RE::CHARACTER_FLAGS;

		constexpr RE::FormID kCurrentFollowerFaction = 0x0005C84E;  // Skyrim.esm, read with houseCARL (1.7 E9)
		constexpr auto       kWatchGap = std::chrono::milliseconds(100);
		constexpr auto       kPinGap = std::chrono::milliseconds(250);
		constexpr auto       kGiveBackAfter = std::chrono::milliseconds(300);

		std::atomic_bool g_open = false;
		std::atomic_bool g_consolePending = false;
		std::atomic<int> g_watchGeneration = 0;

		RE::ActorHandle   g_target;
		bool              g_targetIsPlayer = true;
		// The body each character had when this opening first changed it (FormID -> OBody preset name,
		// "" if none): what the body undo gives back (D344). Cleared at every opening and closing.
		std::unordered_map<std::uint32_t, std::string> g_bodyBefore;
		std::string       g_refusal;  // told to the page on opening
		bool              g_sentFirst = false;
		bool              g_ownPause = false;  // numPausesGame raised by us
		bool              g_backendPause = false;
		std::string       g_backendName;
		Clock::time_point g_openedAt{};
		Clock::time_point g_lastPin{};
		bool              g_installed = false;

		// ---- the actor, read ----------------------------------------------

		RE::Actor* TargetActor()
		{
			return g_target.get().get();
		}

		bool Female(RE::Actor* a_actor)
		{
			auto* base = a_actor->GetActorBase();
			return base && base->GetSex() == RE::SEX::kFemale;
		}

		std::string NameOf(RE::Actor* a_actor)
		{
			const char* n = a_actor->GetDisplayFullName();
			return n ? n : "";
		}

		bool IsFollower(RE::Actor* a_actor)
		{
			if (a_actor->IsPlayerTeammate()) {
				return true;
			}
			auto* faction = RE::TESForm::LookupByID<RE::TESFaction>(kCurrentFollowerFaction);
			return faction && a_actor->IsInFaction(faction);
		}

		Proto::Refusal JudgeActor(RE::Actor* a_actor)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			const bool isPlayer = a_actor == player;
			auto*      base = a_actor->GetActorBase();
			return Proto::Judge(isPlayer, !isPlayer && a_actor->IsPlayerTeammate(), !isPlayer && IsFollower(a_actor),
				base && base->IsUnique(), !NameOf(a_actor).empty(), a_actor->IsDead(), a_actor->Is3DLoaded());
		}

		std::string IdOfActor(RE::Actor* a_actor)
		{
			return Proto::IdOf(a_actor == RE::PlayerCharacter::GetSingleton(), a_actor->GetFormID());
		}

		// The followers loaded now (a follower that is not loaded cannot be
		// edited), judged, with the player first.
		json ActorList()
		{
			json list = json::array();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player) {
				list.push_back({ { "id", "player" }, { "name", NameOf(player) }, { "player", true },
					{ "ok", JudgeActor(player) == Proto::Refusal::kNone }, { "why", Proto::Why(JudgeActor(player)) } });
			}
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (auto& handle : lists->highActorHandles) {
					auto actor = handle.get();
					if (!actor || actor.get() == player || !IsFollower(actor.get())) {
						continue;
					}
					const auto r = JudgeActor(actor.get());
					list.push_back({ { "id", IdOfActor(actor.get()) }, { "name", NameOf(actor.get()) }, { "player", false },
						{ "ok", r == Proto::Refusal::kNone }, { "why", Proto::Why(r) } });
				}
			}
			return list;
		}

		json StateJson()
		{
			auto* actor = TargetActor();
			json  out = { { "open", g_open.load() }, { "backend", g_backendName },
				{ "pause", g_backendPause ? "backend" : (g_ownPause ? "own" : "none") }, { "refusal", g_refusal } };
			if (!actor) {
				out["target"] = nullptr;
				out["actors"] = ActorList();
				return out;
			}
			const bool female = Female(actor);
			out["target"] = { { "id", IdOfActor(actor) }, { "name", NameOf(actor) }, { "female", female },
				{ "race", actor->GetRace() && actor->GetRace()->GetFullName() ? actor->GetRace()->GetFullName() : "" } };
			out["actors"] = ActorList();

			const auto cur = Core::ActorSkin::Read(actor);
			json       skins = json::array();
			for (const auto& e : Core::SkinCatalog::Entries()) {
				if (Core::ActorSkin::Fits(actor, e)) {
					skins.push_back({ { "id", e.id }, { "name", e.name } });
				}
			}
			out["skin"] = { { "state", Core::ActorSkin::ToString(cur.state) }, { "id", cur.id }, { "list", skins } };

			// Without OBody the section does not exist (D007): "ready" false and
			// the page builds nothing.
			const auto body = Core::ObodyLink::CurrentOnActor(actor);
			if (body.ready) {
				out["body"] = { { "ready", true }, { "female", body.female }, { "current", body.preset },
					{ "presets", Core::ObodyLink::PresetNames(body.female) } };
			} else {
				out["body"] = { { "ready", false } };
			}
			return out;
		}

		void PushState(const char* a_why)
		{
			spdlog::info("[actor] state to the page: {}", a_why);
			Bridge::Send("actor", StateJson());
		}

		void Result(const char* a_op, bool a_ok, const std::string& a_why)
		{
			Bridge::Send("actor-result", { { "op", a_op }, { "ok", a_ok }, { "why", a_why } });
		}

		// ---- freeze: Edit/Freeze, for any actor ---------------------------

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
		Saved             g_saved;
		RE::ActorHandle   g_frozen;

		void PinBlink(RE::Actor* a_actor)
		{
			if (auto* face = a_actor->GetFaceGenAnimationData()) {
				face->eyesBlinkingTimer = (std::numeric_limits<float>::max)();
			}
		}

		void Freeze(RE::Actor* a_actor)
		{
			auto& flags = a_actor->GetActorRuntimeData().boolFlags;
			g_saved = {};
			g_saved.graphUpdate = flags.all(BoolFlags::kShouldAnimGraphUpdate);
			g_saved.aiEnabled = a_actor->IsAIEnabled();
			auto* controller = a_actor->GetCharController();
			if (controller) {
				g_saved.haveController = true;
				g_saved.notPushable = controller->flags.all(CharFlags::kNotPushable);
				g_saved.recordHits = controller->flags.all(CharFlags::kRecordHits);
				g_saved.hitFlags = controller->flags.all(CharFlags::kHitFlags);
			}
			if (auto* face = a_actor->GetFaceGenAnimationData()) {
				g_saved.haveFace = true;
				g_saved.blinkTimer = face->eyesBlinkingTimer;
			}
			flags.reset(BoolFlags::kShouldAnimGraphUpdate);
			if (controller) {
				controller->flags.set(CharFlags::kNotPushable);
				controller->flags.reset(CharFlags::kRecordHits, CharFlags::kHitFlags);
			}
			a_actor->EnableAI(false);
			a_actor->StopMoving(1.0f);
			PinBlink(a_actor);
			g_lastPin = Clock::now();
			g_frozen = a_actor->GetHandle();
			spdlog::info("[actor] {:08X} frozen: saved graphUpdate {} ai {} controller {} (notPushable {} recordHits {} hitFlags {}) "
						 "face {}",
				a_actor->GetFormID(), g_saved.graphUpdate, g_saved.aiEnabled, g_saved.haveController, g_saved.notPushable,
				g_saved.recordHits, g_saved.hitFlags, g_saved.haveFace);
		}

		// Puts back only what was true before. An actor that is gone (unloaded
		// and freed) has nothing to put back to.
		void Thaw(const char* a_why)
		{
			auto actor = g_frozen.get();
			g_frozen.reset();
			if (!actor) {
				spdlog::info("[actor] thaw ({}): the frozen actor is gone - nothing to put back", a_why);
				return;
			}
			auto* a = actor.get();
			auto& flags = a->GetActorRuntimeData().boolFlags;
			if (g_saved.graphUpdate) {
				flags.set(BoolFlags::kShouldAnimGraphUpdate);
			}
			if (g_saved.haveController) {
				if (auto* controller = a->GetCharController()) {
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
			a->EnableAI(g_saved.aiEnabled);
			if (g_saved.haveFace) {
				if (auto* face = a->GetFaceGenAnimationData()) {
					face->eyesBlinkingTimer = g_saved.blinkTimer;
				}
			}
			spdlog::info("[actor] {:08X} released ({})", a->GetFormID(), a_why);
		}

		// ---- the menus of the game ----------------------------------------

		// A menu that makes the panel refuse to open. The pause is the general
		// test; the names are the menus that do not pause (the console, a
		// dialogue) or that a loading hides.
		const char* BlockingMenu()
		{
			auto* ui = RE::UI::GetSingleton();
			if (!ui) {
				return "no UI";
			}
			static constexpr const char* kNames[] = { "RaceSex Menu", "Console", "Dialogue Menu", "Loading Menu", "Fader Menu",
				"MessageBoxMenu", "Main Menu", "Journal Menu", "InventoryMenu", "ContainerMenu", "BarterMenu", "GiftMenu",
				"MapMenu", "MagicMenu", "FavoritesMenu", "TweenMenu", "StatsMenu", "Sleep/Wait Menu", "Lockpicking Menu",
				"Book Menu", "Crafting Menu", "Training Menu", "LevelUp Menu", "Cursor Menu" };
			for (const char* n : kNames) {
				if (ui->IsMenuOpen(n)) {
					return n;
				}
			}
			if (ui->GameIsPaused()) {
				return "a menu that pauses the game";
			}
			return nullptr;
		}

		// The menus the frameworks open for their own focus, and the game's
		// ever-present ones: not a cause to close.
		bool IgnoredMenu(std::string_view a_name)
		{
			static constexpr std::string_view kParts[] = { "Prisma", "Magelight", "Cursor", "HUD", "Overlay", "SKSE" };
			for (const auto p : kParts) {
				if (a_name.find(p) != std::string_view::npos) {
					return true;
				}
			}
			return false;
		}

		// ---- the pause ----------------------------------------------------

		void RaiseOwnPause()
		{
			if (auto* ui = RE::UI::GetSingleton()) {
				++ui->numPausesGame;
				g_ownPause = true;
				spdlog::info("[actor] own pause: numPausesGame raised to {} (INFERRED to pause; read at the bench)",
					ui->numPausesGame);
			}
		}

		void LowerOwnPause()
		{
			if (!g_ownPause) {
				return;
			}
			g_ownPause = false;
			if (auto* ui = RE::UI::GetSingleton()) {
				if (ui->numPausesGame > 0) {
					--ui->numPausesGame;
				}
				spdlog::info("[actor] own pause let go: numPausesGame {}", ui->numPausesGame);
			}
		}

		void LogPause(const char* a_moment)
		{
			auto* ui = RE::UI::GetSingleton();
			spdlog::info("[actor] pause read {}: paused {} numPausesGame {} (backend {}, backend pause {}, own pause {})", a_moment,
				ui && ui->GameIsPaused() ? 1 : 0, ui ? ui->numPausesGame : 0, g_backendName, g_backendPause, g_ownPause);
		}

		// ---- the watch ------------------------------------------------------

		void Watch(int a_generation);

		void ScheduleWatch(int a_generation)
		{
			std::thread([a_generation]() {
				std::this_thread::sleep_for(kWatchGap);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([a_generation]() { Watch(a_generation); });
				}
			}).detach();
		}

		void Watch(int a_generation)
		{
			if (!g_open || a_generation != g_watchGeneration.load()) {
				return;
			}
			auto* actor = TargetActor();
			if (!actor || !actor->Is3DLoaded() || actor->IsDead()) {
				Close(!actor ? "the character is gone" : (actor->IsDead() ? "the character died" : "the character unloaded"));
				return;
			}
			if (!g_sentFirst && Panel::PageReady()) {
				g_sentFirst = true;
				PushState("opened");
				LogPause("with the page ready");
			}
			const auto now = Clock::now();
			if (now - g_lastPin >= kPinGap) {
				PinBlink(actor);
				g_lastPin = now;
			}
			ScheduleWatch(a_generation);
		}

		// ---- the menu sink ------------------------------------------------

		class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			static MenuSink* Get()
			{
				static MenuSink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event,
				RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string_view name = a_event->menuName.c_str();
				if (a_event->opening && g_open && !IgnoredMenu(name)) {
					const std::string why = std::string("a menu of the game opened over it: ") + std::string(name);
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([why]() { Close(why.c_str()); });
					}
				}
				if (!a_event->opening && name == RE::RaceSexMenu::MENU_NAME && ActorKey::Listening()) {
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { ActorKey::Cancel("the editor closed"); });
					}
				}
				// The console command was typed with the console open: the panel
				// opens when it closes.
				if (!a_event->opening && name == "Console" && g_consolePending.exchange(false)) {
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { Open("console command"); });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// ---- the input sink -------------------------------------------------

		// Which of Shift, Ctrl and Alt are down (the bits of Proto::ModifierBit), counted from the
		// same event stream the game reads, so a key another mod injects counts as a key held. The
		// open key acts with exactly the ones chosen: with one more or one less it is another
		// combination, the game's (D340, D365).
		std::atomic<int> g_modifierMask{ 0 };
		// Of those, the ones that were really held - the system said so too - when they went down.
		// A release the game does not hear (Alt+Tab: it goes to the other window) would leave the
		// bit set and the open key mute; asked at the moment of use, the system says the key is not
		// held any more and the bit goes. Only in that direction, and only for a key it once knew
		// as held: a bit that came from an injected event has its events alone. A hook on the loss
		// of the window's focus would cover Alt+Tab only, and on another thread (D365).
		std::atomic<int> g_physicalMask{ 0 };
		// The modifiers really pressed (as above) whose press the game saw and whose release it has
		// not: what Close gives back when the backend took the release (GiveBackModifiers).
		std::atomic<int> g_gameMask{ 0 };
		// How many key presses and releases the sink may still log for this opening: the proof, in
		// the log, of which keys reach the game's input while the panel is open (D343).
		std::atomic<int> g_heardBudget{ 0 };
		std::atomic<int> g_pressBudget{ 8 };
		std::atomic<int> g_otherBudget{ 16 };
		// The keys whose press the panel took from the game, until their release: nothing, their
		// repeats (kRepeats), or their repeats and the release too (kAll, D344).
		enum : std::uint8_t
		{
			kNotTaken,
			kRepeats,
			kAll
		};
		std::array<std::atomic<std::uint8_t>, 256> g_taken{};

		// The modifiers the system says are held now, as the same bits.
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

		void TrackModifier(int a_bit, bool a_pressed, bool a_up)
		{
			if (a_pressed) {
				if (!(g_modifierMask.load() & a_bit)) {
					g_modifierMask |= a_bit;
					g_physicalMask &= ~a_bit;
					g_physicalMask |= SystemModifiers() & a_bit;
				}
			} else if (a_up) {
				g_modifierMask &= ~a_bit;
				g_physicalMask &= ~a_bit;
			}
		}

		// kShift, kCtrl and kAlt held now, with the bits that lost their release let go.
		int HeldModifiers()
		{
			const int mask = g_modifierMask.load();
			const int kept = mask ? Proto::HeldBits(mask, g_physicalMask.load(), SystemModifiers()) : 0;
			if (kept != mask) {
				spdlog::info("[actor] modifiers {:X} of {:X} are not held any more (their release was not heard) - let go", mask & ~kept,
					mask);
				g_modifierMask &= kept;
				g_physicalMask &= kept;
			}
			return Proto::Modifiers(kept);
		}

		// The panel takes a key that is not F1-F12 only where it could act: with a menu of the game
		// open it would be refused, and the key may be what that menu or a text field is waiting for
		// (D365). F1-F12 stay taken there, as they were.
		bool FunctionKey(int a_dik)
		{
			return (a_dik >= 0x3B && a_dik <= 0x44) || a_dik == 0x57 || a_dik == 0x58;
		}

		int InputSinkIndex();

		class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static InputSink* Get()
			{
				static InputSink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_event) {
					return RE::BSEventNotifyControl::kContinue;
				}
				for (auto* e = *a_event; e; e = e->next) {
#ifndef LIFECAST_VR
					// The page's cursor speed (D454, D455): this sink is the first, so the delta is
					// read and changed before the game moves its cursor (Panel/Cursor.h).
					if (e->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
						Cursor::OnMouseMove(static_cast<RE::MouseMoveEvent*>(e), &InputSinkIndex);
						continue;
					}
#endif
					if (e->GetDevice() != RE::INPUT_DEVICES::kKeyboard) {
						continue;
					}
					auto* b = e->AsButtonEvent();
					if (!b) {
						continue;
					}
					const bool open = g_open.load();
					const int  dik = static_cast<int>(b->GetIDCode());
					const bool down = b->IsDown();
					const bool up = b->IsUp();
					const int  bit = Proto::ModifierBit(dik);
					const bool known = dik >= 0 && dik < 256;
					const auto pair = ActorKey::Current();
					const auto zero = [b]() {
						b->GetRuntimeData().value = 0.0f;
						b->GetRuntimeData().heldDownSecs = 0.0f;
					};
					if (bit) {
						TrackModifier(bit, b->IsPressed(), up);
					}
					// Only the open key and the modifier keys are logged: a log of every key would be a
					// record of what the player types (the other keys are read by the probe, never here).
					if (open && (dik == pair.key || bit) && (down || up) && g_heardBudget.load() > 0) {
						--g_heardBudget;
						spdlog::info("[actor] heard key {} {} with the panel open (modifiers down {})", dik, down ? "down" : "up",
							HeldModifiers());
					}
					// Settings waits for the new open key (Panel/ActorKey.h): whatever is pressed is for it
					// and for nothing else.
					const bool listening = ActorKey::Listening();
					if (listening && down && !bit) {
						ActorKey::HeardFromGame(dik);
					}
					if (!listening && dik == pair.key && down) {
						const int held = HeldModifiers();
						if (!Proto::ModifiersMatch(held, pair.modifiers)) {
							if (g_otherBudget.load() > 0) {
								--g_otherBudget;
								spdlog::info("[actor] open key pressed with modifiers {} and not {} - not the panel's (panel {})", held,
									pair.modifiers, open ? "open" : "closed");
							}
						} else if (open || FunctionKey(dik) || !BlockingMenu()) {
							// The first presses: where this sink stands among the game's input sinks, and
							// what the event carried before it was zeroed (lc-17-e9c: the first `down` of the
							// open key reached a sink behind this one, D344, D345).
							if (g_pressBudget.load() > 0) {
								--g_pressBudget;
								if (auto* in = RE::BSInputDeviceManager::GetSingleton()) {
									spdlog::info("[actor] open key press taken: sink index {} of {} (panel {}), value {} held {} before zeroing",
										InputSinkIndex(), in->sinks.size(), open ? "open" : "closed", b->GetRuntimeData().value,
										b->GetRuntimeData().heldDownSecs);
								}
							}
							if (auto* tasks = SKSE::GetTaskInterface()) {
								if (open) {
									tasks->AddTask([]() { Close("the open key"); });
								} else {
									tasks->AddTask([]() { Open("the open key"); });
								}
							}
							// The press and its repeats are the panel's, closed or open: the game never sees
							// it down. With the panel open the backend takes the release (lc-17-e9b, boots B
							// and C: a `down` at the opening and no `up` left the key held in the game's
							// input); a press the game never saw has nothing to release (D343).
							if (known) {
								g_taken[dik] = kRepeats;
							}
							zero();
							continue;
						}
					}
					const bool take = open || listening;
					if (up) {
						// The release of a key whose press the panel took is the panel's too: the game
						// never saw the press, so it gets no release (lc-17-e9c, boot A: a lone `up` of
						// F9 reached the game). A release of any other key goes on: nothing is left
						// held (D344). And so does the release of a modifier whose press the game did see
						// before the panel opened, whatever happened to a later press of it (D365).
						const bool ours = known && g_taken[dik].exchange(kNotTaken) == kAll;
						if (bit && (g_gameMask.load() & bit)) {
							g_gameMask &= ~bit;
						} else if (ours) {
							zero();
						}
						continue;
					}
					if (down) {
						if (!take) {
							if (known) {
								g_taken[dik] = kNotTaken;
							}
							g_gameMask |= bit & g_physicalMask.load();
							continue;
						}
						// The press is taken from the game: no value, no held time - neither down, nor
						// held, nor up. The release too, only as the first sink to see the press: if
						// another sink saw it before this one, that sink needs the release (D345).
						if (known) {
							g_taken[dik] = InputSinkIndex() == 0 ? kAll : kRepeats;
						}
						zero();
						continue;
					}
					// The repeats of a held key: the panel's while it is open, and afterwards those of a
					// press it took. Only a press marks the key: a key held since before the panel opened
					// keeps its release, or the game would hold it for good (D365).
					if (take || (known && g_taken[dik].load() != kNotTaken)) {
						zero();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// A sink prepended earlier is heard earlier: every opening puts ours
		// first again, ahead of what a backend prepended since.
		void PrependInputSink()
		{
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				input->RemoveEventSink(InputSink::Get());
				input->PrependEventSink(InputSink::Get());
			}
		}

		// Where this sink stands among the game's input sinks (-1: not there). Read inside a
		// notification it is the same thread that holds the lock; elsewhere it is a diagnostic.
		int InputSinkIndex()
		{
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				for (std::uint32_t i = 0; i < input->sinks.size(); ++i) {
					if (input->sinks[i] == static_cast<RE::BSTEventSink<RE::InputEvent*>*>(InputSink::Get())) {
						return static_cast<int>(i);
					}
				}
			}
			return -1;
		}

		// On the game thread, outside the input notification: put the sink at index 0 if it is not
		// there. A prepend made while the manager is notifying goes to the pending list and ends up
		// LAST (BSTEvent.h, PrependEventSink and SendEvent); kDataLoaded comes on a worker thread
		// while the game thread notifies every frame, so the prepend of Install ended last
		// (lc-17-e9d: sink index 31 of 32, 27 of 28, 25 of 26 at the first press).
		void EnsureFirstNow(const char* a_why, int a_triesLeft)
		{
			constexpr int kTries = 20;
			auto*         input = RE::BSInputDeviceManager::GetSingleton();
			if (!input) {
				return;
			}
			const int used = kTries - a_triesLeft + 1;
			if (!input->notifying && InputSinkIndex() != 0) {
				input->RemoveEventSink(InputSink::Get());
				input->PrependEventSink(InputSink::Get());
			}
			const int index = InputSinkIndex();
			if (index == 0) {
				spdlog::info("[actor] input sink at index 0 of {} ({}, try {})", input->sinks.size(), a_why, used);
				return;
			}
			if (a_triesLeft > 1) {
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([a_why, a_triesLeft]() { EnsureFirstNow(a_why, a_triesLeft - 1); });
				}
				return;
			}
			// Written once per request, when the tries are spent (D345).
			spdlog::warn("[actor] input sink not moved to the front after {} tries ({}; index {} of {})", used, a_why, index,
				input->sinks.size());
		}

		// ---- a modifier the game still thinks is held ----------------------

		// The modifier that opened the panel was seen down by the game; released while the panel is
		// open, its release goes to the backend that has the keyboard (Magelight, the SKSE Menu
		// Framework - D343) and the game would keep it held: sneaking, or running, with no key down.
		// Once the panel is closed and the keyboard is the game's again, a modifier that the system
		// says is NOT held and whose release never came is released to the game's input sinks, as
		// the event that was lost. One that is still held gets its own release later. Game thread,
		// outside the input notification.
		void GiveBackModifiers()
		{
			const int lost = g_gameMask.load() & ~SystemModifiers();
			auto*     input = RE::BSInputDeviceManager::GetSingleton();
			auto*     map = RE::ControlMap::GetSingleton();
			if (!lost || !input || !map || g_open) {
				return;
			}
			// One event, kept: it is the game's memory and is used again the next time.
			static RE::ButtonEvent* s_event =
				RE::ButtonEvent::Create(RE::INPUT_DEVICE::kKeyboard, RE::BSFixedString(""), 0, 0.0f, 0.1f);
			if (!s_event) {
				return;
			}
			for (int i = 0; i < 6; ++i) {
				if (!(lost & (1 << i))) {
					continue;
				}
				const auto dik = static_cast<std::uint32_t>(Proto::kModifierDiks[i]);
				const std::string use(map->GetUserEventName(dik, RE::INPUT_DEVICE::kKeyboard));
				s_event->next = nullptr;
				s_event->SetUserEvent(RE::BSFixedString(use.c_str()));
				s_event->SetIDCode(dik);
				s_event->GetRuntimeData().value = 0.0f;
				s_event->GetRuntimeData().heldDownSecs = 0.1f;
				spdlog::info("[actor] the release of key 0x{:X} (\"{}\") was lost while the panel was open - given to the game", dik, use);
				RE::InputEvent* head = s_event;
				input->SendEvent(&head);
			}
		}

		void GiveBackModifiersSoon()
		{
			std::thread([]() {
				std::this_thread::sleep_for(kGiveBackAfter);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([]() { GiveBackModifiers(); });
				}
			}).detach();
		}

		// ---- the page's messages ------------------------------------------

		void Handle(std::string_view a_type, const json& a_data)
		{
			const auto cmd = Proto::Parse(a_type, a_data);
			if (cmd.op == Proto::Op::kBad) {
				spdlog::warn("[actor] {} ignored: {}", a_type, cmd.why);
				Result(std::string(a_type).c_str(), false, cmd.why);
				return;
			}
			if (!g_open) {
				spdlog::warn("[actor] {} with the panel closed - ignored", a_type);
				return;
			}
			if (cmd.op == Proto::Op::kClose) {
				Close("the page asked");
				return;
			}
			if (cmd.op == Proto::Op::kGet) {
				PushState("the page asked");
				return;
			}
			if (cmd.op == Proto::Op::kPick) {
				RE::Actor* picked = cmd.player ? RE::PlayerCharacter::GetSingleton() :
				                                 RE::TESForm::LookupByID<RE::Actor>(cmd.formId);
				if (!picked) {
					spdlog::warn("[actor] pick: no actor for {}", a_data.dump());
					Result("actor-pick", false, "No such character.");
					return;
				}
				const auto r = JudgeActor(picked);
				if (r != Proto::Refusal::kNone) {
					spdlog::info("[actor] pick {:08X} refused: {}", picked->GetFormID(), Proto::Why(r));
					Result("actor-pick", false, Proto::Why(r));
					return;
				}
				if (picked != TargetActor()) {
					Thaw("another character was picked");
					g_target = picked->GetHandle();
					g_targetIsPlayer = picked == RE::PlayerCharacter::GetSingleton();
					g_refusal.clear();
					Freeze(picked);
					spdlog::info("[actor] target is now {:08X} \"{}\"", picked->GetFormID(), NameOf(picked));
				}
				PushState("another character was picked");
				return;
			}

			auto* actor = TargetActor();
			if (!actor || JudgeActor(actor) != Proto::Refusal::kNone) {
				Close("the character can no longer be edited");
				return;
			}
			std::string why;
			switch (cmd.op) {
			case Proto::Op::kSkinSet: {
				const auto r = Core::ActorSkin::Apply(actor, cmd.text, why);
				Result("actor-skin-set", r == Core::ActorSkin::Result::kOk, why.empty() ? Core::ActorSkin::ToString(r) : why);
				break;
			}
			case Proto::Op::kSkinRemove: {
				const auto r = Core::ActorSkin::Remove(actor, why);
				Result("actor-skin-remove", r == Core::ActorSkin::Result::kOk, why.empty() ? Core::ActorSkin::ToString(r) : why);
				break;
			}
			case Proto::Op::kBodySet: {
				if (!g_bodyBefore.contains(actor->GetFormID())) {
					const auto before = Core::ObodyLink::CurrentOnActor(actor);
					if (before.ready) {
						g_bodyBefore[actor->GetFormID()] = before.preset;
					}
				}
				const auto r = Core::ObodyLink::AssignToActor(actor, cmd.text);
				Result("actor-body-set", r == Core::ObodyLink::BodyResult::kOk, Core::ObodyLink::ToString(r));
				break;
			}
			case Proto::Op::kBodyUndo: {
				// The undo gives back the body the character had before the first change of this
				// opening; "" only if it had none. No change made = nothing to give back (D344).
				Core::ObodyLink::BodyResult r = Core::ObodyLink::BodyResult::kOk;
				if (const auto it = g_bodyBefore.find(actor->GetFormID()); it != g_bodyBefore.end()) {
					r = it->second.empty() ? Core::ObodyLink::UndoOnActor(actor) : Core::ObodyLink::AssignToActor(actor, it->second);
					g_bodyBefore.erase(it);
				}
				Result("actor-body-undo", r == Core::ObodyLink::BodyResult::kOk, Core::ObodyLink::ToString(r));
				break;
			}
			default:
				break;
			}
			PushState("after a change");
		}

		// ---- the console command --------------------------------------------

		bool RunConsole()
		{
			if (g_open) {
				Close("console command");
				return true;
			}
			// Typed with the console open: it opens when the console closes.
			g_consolePending = true;
			RE::ConsoleLog::GetSingleton()->Print("Lifecast: the actor panel opens when the console closes.");
			spdlog::info("[actor] console command heard - waiting for the console to close");
			return true;
		}

		template <class Sig>
		struct Thunk;
		template <class R, class... A>
		struct Thunk<R(A...)>
		{
			static R Call(A...) { return RunConsole(); }
		};

		// The commands of the game's table that this DLL may take over, in
		// order: a debug command that nothing in this tree uses. The one taken
		// is logged; none found means no console command, only the key.
		void HijackConsole()
		{
			static constexpr const char* kCandidates[] = { "TestSeenData", "ToggleHeightFix", "TestBlockedData" };
			for (const char* name : kCandidates) {
				auto* cmd = RE::SCRIPT_FUNCTION::LocateConsoleCommand(name);
				if (!cmd) {
					continue;
				}
				cmd->functionName = "LifecastActors";
				cmd->shortName = "lcactor";
				cmd->helpString = "Opens the Lifecast panel for the skin and the body of a follower or the player.";
				cmd->numParams = 0;
				cmd->executeFunction = &Thunk<std::remove_pointer_t<decltype(cmd->executeFunction)>>::Call;
				spdlog::info("[actor] console command \"lcactor\" (LifecastActors) takes over \"{}\"", name);
				return;
			}
			spdlog::warn("[actor] no console command could be taken over - only the key opens the panel");
		}
	}

	bool IsOpen()
	{
		return g_open;
	}

	void Open(const char* a_why)
	{
		if (g_open) {
			return;
		}
		if (!HasBackend()) {
			spdlog::info("[actor] not opened ({}): no backend", a_why);
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Is3DLoaded() || !player->GetParentCell()) {
			spdlog::info("[actor] not opened ({}): no game is running", a_why);
			return;
		}
		if (const char* menu = BlockingMenu()) {
			spdlog::info("[actor] not opened ({}): {} is open", a_why, menu);
			return;
		}

		// The character: the follower under the crosshair, else the player.
		RE::Actor* chosen = player;
		g_refusal.clear();
		if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
			if (auto ref = pick->GetActiveTarget().get(); ref) {
				if (auto* aimed = ref->As<RE::Actor>(); aimed && aimed != player) {
					const auto r = JudgeActor(aimed);
					if (r == Proto::Refusal::kNone) {
						chosen = aimed;
					} else {
						g_refusal = Proto::Why(r);
						spdlog::info("[actor] the crosshair is on {:08X} \"{}\" - refused: {}", aimed->GetFormID(), NameOf(aimed),
							g_refusal);
					}
				}
			}
		}
		if (JudgeActor(chosen) != Proto::Refusal::kNone) {
			spdlog::info("[actor] not opened ({}): the character cannot be edited: {}", a_why, Proto::Why(JudgeActor(chosen)));
			return;
		}
		if (!Panel::Ensure()) {
			spdlog::info("[actor] not opened ({}): the page could not be created", a_why);
			return;
		}

		g_bodyBefore.clear();
		g_target = chosen->GetHandle();
		g_targetIsPlayer = chosen == player;
		g_sentFirst = false;
		g_backendName = BackendName();
		Freeze(chosen);

		// The pause first, so it is in the focus that is about to be taken.
		g_backendPause = g_backendName == "prisma" || g_backendName == "magelight";
		if (g_backendPause) {
			Panel::SetWorldPause(true);
		} else {
			RaiseOwnPause();
		}
		g_open = true;
		g_heardBudget = 40;
		g_openedAt = Clock::now();
		PrependInputSink();
		Panel::DisarmFocusChord();
		Panel::SetVisibleQuiet(true);
		Panel::RequestFocus();

		spdlog::info("[actor] opened ({}) on {:08X} \"{}\" - backend {}, pause by {}", a_why, chosen->GetFormID(), NameOf(chosen),
			g_backendName, g_backendPause ? "the backend" : "the Lifecast");
		LogPause("at opening");
		ScheduleWatch(++g_watchGeneration);
	}

	void Close(const char* a_why)
	{
		if (!g_open) {
			return;
		}
		g_open = false;
		++g_watchGeneration;
		if (Panel::PageReady()) {
			Bridge::Send("actor-closed", { { "why", a_why } });
		}
		Panel::ReleaseFocus();
		Panel::SetVisibleQuiet(false);
		Panel::SetWorldPause(false);
		LowerOwnPause();
		Thaw(a_why);
		g_bodyBefore.clear();
		g_target.reset();
		g_refusal.clear();
		spdlog::info("[actor] closed: {} (open for {} ms)", a_why,
			std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_openedAt).count());
		LogPause("at closing");
		GiveBackModifiersSoon();
	}

	void EnsureInputSinkFirst(const char* a_why)
	{
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([a_why]() { EnsureFirstNow(a_why, 20); });
		}
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		g_installed = true;

		ActorKey::Install();
		// Not a plain prepend: this runs on a worker thread (see EnsureFirstNow).
		EnsureInputSinkFirst("install");
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuSink::Get());
		}

		Bridge::On("actor-get", [](const json& d) { Handle("actor-get", d); });
		Bridge::On("actor-pick", [](const json& d) { Handle("actor-pick", d); });
		Bridge::On("actor-skin-set", [](const json& d) { Handle("actor-skin-set", d); });
		Bridge::On("actor-skin-remove", [](const json& d) { Handle("actor-skin-remove", d); });
		Bridge::On("actor-body-set", [](const json& d) { Handle("actor-body-set", d); });
		Bridge::On("actor-body-undo", [](const json& d) { Handle("actor-body-undo", d); });
		Bridge::On("actor-close", [](const json& d) { Handle("actor-close", d); });

		HijackConsole();
		const auto pair = ActorKey::Current();
		spdlog::info("[actor] installed - open key 0x{:X} modifiers {} ({})", pair.key, pair.modifiers,
			Proto::KeyText(pair.key, pair.modifiers));
	}
}
