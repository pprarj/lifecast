// Compare.cpp
// Lifecast
//
// THE WORD "twin" DOES NOT APPEAR IN A STRING LITERAL HERE, and that is not
// style. A release build of this plugin is checked by scanning the DLL for
// the byte string that only the throwaway test code ever logs, and that
// string is "twin"; a production log line carrying the word would make the
// check report test code that is not linked in. The comments are free - they
// do not ship - and the word the player-facing side uses is "the second
// figure" anyway.

#include "Edit/Compare.h"

#include "Core/RaceMenuSync.h"
#include "Core/SkeeLink.h"
#include "Edit/Appearance.h"
#include "Edit/LetGo.h"
#include "Edit/Session.h"
#include "Edit/WaitSpot.h"
#include "Panel/Bridge.h"
#include "Panel/Stage.h"
#include "Preset/Library.h"

#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace Lifecast::Edit::Compare
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// ----- what is kept, and for how long ------------------------------------
		//
		// One twin at a time, and none outlives the opening she was born in.
		// A reference left standing in the world - disabled - went into the
		// save, and the game that wrote it no longer loaded (E36: a new game
		// with Compare used, saved, closed and loaded crashed every time, with
		// this plugin installed or not). So when the editor closes she is
		// disabled, and once her body is gone she is deleted (Retire, Reap), and
		// the next opening makes a new one - which is also the only figure that
		// draws (g_available). Deleted with her body still loaded and in the
		// same tick as the Disable is what poisoned the next duplicate in V099;
		// Reap is the only place that deletes, and it never does that. The
		// duplicated base has no unmake and stays behind, unreferenced.
		//
		// Deleted is not enough. A deleted reference can still be written to the
		// save - it was, in the autosave the Finish button makes, in the one save
		// that crashed after the fix above - and the base it points at never is,
		// so the game that loads it builds an actor out of nothing. Every
		// reference this module places is therefore also refused by the save
		// itself: Character::CheckSaveGame answers false for it (KeepOutOfSave).

		RE::TESNPC*         g_base = nullptr;  // the duplicate she is made of
		RE::ObjectRefHandle g_twin{};          // her reference
		std::vector<RE::ObjectRefHandle> g_made;  // every reference this module placed, this game, until retired

		// A figure this module has let go of and has not deleted yet (D356). She
		// is deleted by Reap, and only when the engine is done with her. One let
		// go still enabled (tend) is kept culled by TendLeaving until Reap
		// disables her.
		struct Leaving
		{
			RE::ObjectRefHandle                   handle;
			std::chrono::steady_clock::time_point disableAt{};  // no delete sooner than kLeave after this
			bool                                  asked = false;   // Reap itself called Disable on her
			bool                                  waited = false;  // the line that says why she is still here was written
			bool                                  tend = false;    // let go enabled, at an opening of the editor
			LetGo::Body                           body{};          // of one that is tended
		};
		std::vector<Leaving> g_leaving;
		// The save filter. A figure is known by her form ID AND by her base,
		// both kept for the whole process: a load in the same process leaves
		// the retired figure in memory, deleted, and the save after it would
		// write her with a base no save carries (D248). The base is compared
		// as a pointer and never dereferenced. A form that gets the same ID
		// later has another base and is saved as usual.
		std::mutex                             g_keepOutLock;
		std::unordered_set<RE::FormID>         g_keepOut;       // every reference this module placed
		std::unordered_set<const RE::TESForm*> g_keepOutBases;  // every base this module duplicated
		RE::FormID          g_cellId = 0;      // the cell she was born in
		bool                g_bornInMenu = false;
		Clock::time_point   g_bornAt{};

		bool        g_on = false;  // the comparison, this opening
		// How far the player has turned her from the player's own heading, in
		// radians and kept in (-pi, pi]. Place() adds it, so every placement -
		// the switch-on, the update, a resync - gives it back; it goes to zero
		// when the editor closes and with the figure it belongs to.
		float       g_turn = 0.0f;
		std::string g_why;         // why the last request refused, for the page
		bool        g_cull = false;  // cull her as soon as she has a body to cull

		// E19: she is GONE while the editor is closed, and these are the state of
		// that. Culled is not gone - a culled actor is still in the world with
		// her collision, her name and her dialogue (boot 107).
		constexpr auto    kSettle = LetGo::kSettle;  // how long her body stands before it may be disabled
		constexpr auto    kLeave = LetGo::kLeave;  // how long a Disable stands before a delete
		bool              g_hidden = false;     // Disable() was called on her
		Clock::time_point g_hiddenAt{};           // when
		bool              g_hidePending = false;  // the editor closed; she goes as soon as her body has settled
		Clock::time_point g_settleUntil{};        // no Disable() before this, so none lands on a 3D still in flight
		Clock::time_point g_bodyUntil{};          // her body has stood for kSettle from here on; the closing does not push it
		bool              g_watch = false;        // log where she is a few seconds after her Disable
		Clock::time_point g_watchAt{};
		RE::NiPoint3      g_watchFrom{};

		// With the comparison off she waits to the side of the player and not on
		// the spot she is placed at: culled is not without a body, and standing on
		// the player she pushed the player's body while it was edited and when the
		// editor closed. Measured: on the player she pushes, 60 away she does not.
		WaitSpot::Watch g_wait;       // the watch of this opening
		float           g_waitZ = 0;  // the height she was sent to wait at
		bool            g_waits = false;

		// E21.2 - the player's body morphs as they were when she was born, held
		// until her body is loaded and SKEE can apply them to it.
		std::vector<Core::SkeeLink::MorphValue> g_bodySnapshot;
		bool                                    g_bodyPending = false;

		// Whether the page may offer Compare at all, decided once per opening.
		// She draws only when she was BORN in this opening with the console not
		// open; born with the console open she is present and positioned but not
		// drawn, and so is a figure brought back from an earlier opening, which is
		// why none is (LetFiguresGo). A button that promises
		// that comparison and cannot deliver is worse than none, so when this is
		// false the page does not show the button.
		bool        g_available = false;
		std::string g_availableWhy = "no opening yet";

		bool g_installed = false;

		// E28: every base this module made (to tell her figures from anyone else's
		// when they are counted), and the resync in flight that remakes the copy
		// from the player NOW.
		std::vector<RE::TESNPC*>         g_bases;
		struct Rebirth
		{
			bool              pending = false;
			bool              wasOn = false;
			double            left = 0.0;
			double            right = 1.0;
			Clock::time_point deadline{};
			std::string       why;
			bool              inPlace = false;  // route A: the same reference, its base and its 3D rewritten
			const void*       oldRoot = nullptr;
		} g_rebirth;

		// D362: the copy holds a previewed preset (her record, her body), so she is
		// not the player any more and the next switch-on makes her again.
		bool g_previewed = false;
		// The switch-on's own face load (FaceByPreset) is on the Papyrus queue, and
		// the 3D it asks for is in flight until kSettle after it returned.
		bool              g_faceBusy = false;
		Clock::time_point g_faceReadyAt{};
		// Goes up whenever figures are let go. What was asked of Papyrus for one of
		// them answers with the number it left with, and does not touch the next.
		std::uint32_t g_figureRun = 0;
		// Her drawn head parts are owed a swap, then a last look, once the copy made
		// again has settled (TryParts).
		enum class PartsDue
		{
			kNo,
			kSwap,
			kLook
		};
		PartsDue          g_partsDue = PartsDue::kNo;
		Clock::time_point g_partsAt{};

		// ----- small helpers ------------------------------------------------------

		RE::PlayerCharacter* Player() { return RE::PlayerCharacter::GetSingleton(); }

		// Two views of the same reference, and the difference is not
		// cosmetic: Actor HIDES TESObjectREFR::SetPosition with a two-argument
		// override of its own (Actor.h:384, const NiPoint3&, bool). The probe
		// measured the one-argument TESObjectREFR path, so the placement calls
		// go through TwinRef and stay on the call that was measured. TwinActor
		// is for what only an Actor has - the AI switch and the equip manager.
		RE::TESObjectREFR* TwinRef()
		{
			auto ptr = g_twin.get();
			return ptr ? ptr.get() : nullptr;
		}

		RE::Actor* Twin()
		{
			auto* ref = TwinRef();
			return ref ? ref->As<RE::Actor>() : nullptr;
		}

		std::string P(const RE::NiPoint3& a_p)
		{
			return fmt::format("({:.1f}, {:.1f}, {:.1f})", a_p.x, a_p.y, a_p.z);
		}

		// Something just asked for another 3D of hers, or may have.
		void BodyStirs() { g_bodyUntil = (std::max)(g_bodyUntil, Clock::now() + kSettle); }

		// The same, by a call made for figures already let go.
		void LeavingStir()
		{
			for (auto& l : g_leaving) {
				if (l.tend) {
					l.body.Stir(Clock::now());
				}
			}
		}

		RE::FormID CellOf(RE::TESObjectREFR* a_ref)
		{
			auto* cell = a_ref ? a_ref->GetParentCell() : nullptr;
			return cell ? cell->GetFormID() : 0;
		}

		// True when there is a twin AND she is in the room the player is in.
		// Both halves matter: a handle can outlive its reference, and a
		// reference in another cell is one this module will not move (boot 92
		// measured that she does not draw again after a cell change).
		bool TwinHere()
		{
			auto* actor = Twin();
			if (!actor) {
				return false;
			}
			const auto mine = CellOf(Player());
			// A disabled reference may not report a parent cell, and she never
			// leaves the one she was born in (Place refuses to), so the cell she
			// was born in is the answer while she is away.
			const auto hers = g_hidden ? g_cellId : CellOf(actor);
			return mine != 0 && hers == mine;
		}

		const char* LevelName(RE::PROCESS_TYPE a_level)
		{
			switch (a_level) {
			case RE::PROCESS_TYPE::kNone:
				return "kNone";
			case RE::PROCESS_TYPE::kHigh:
				return "kHigh";
			case RE::PROCESS_TYPE::kMiddleHigh:
				return "kMiddleHigh";
			case RE::PROCESS_TYPE::kMiddleLow:
				return "kMiddleLow";
			case RE::PROCESS_TYPE::kLow:
				return "kLow";
			default:
				return "?";
			}
		}

		// Everything the E19 lines read back about one actor, in one place so
		// the figure and the player are read by the SAME fields. Each part is
		// a plain getter; nothing here writes.
		std::string Read(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return "absent";
			}
			auto* root = a_actor->Get3D(false);
			return fmt::format("level {} | AI {} | disabled {} | activation blocked {} | 3D {}{} | at {}",
				LevelName(a_actor->GetProcessLevel()), a_actor->IsAIEnabled() ? "ON" : "off",
				a_actor->IsDisabled() ? "YES" : "no", a_actor->IsActivationBlocked() ? "YES" : "no",
				a_actor->Is3DLoaded() ? "loaded" : "NOT loaded", root ? (root->GetAppCulled() ? ", culled" : ", not culled") : "",
				P(a_actor->GetPosition()));
		}

		void Push(const char* a_why)
		{
			auto* actor = Twin();
			spdlog::info("[compare] {}: on = {}{}{} | she is {}", a_why, g_on, g_why.empty() ? "" : " - why: ",
				g_why.empty() ? "" : g_why.c_str(),
				actor ? fmt::format("{:08X} at {} in cell {:08X}, 3D {}", actor->GetFormID(),
						   P(actor->GetPosition()), CellOf(actor), actor->Is3DLoaded() ? "loaded" : "NOT loaded")
					  : std::string("absent"));

			nlohmann::json out{ { "on", g_on }, { "available", g_available } };
			if (!g_why.empty()) {
				out["why"] = g_why;
			}
			Panel::Bridge::Send("compare", out);
		}

		// ----- the clothes (E3b.2) ------------------------------------------------

		struct Worn
		{
			RE::TESBoundObject* object = nullptr;
			RE::ExtraDataList*  extraList = nullptr;
		};

		// Every stack GetWorn() finds true, one entry each - the same walk
		// Edit/Undress does, and for the same reason: an object can have more
		// than one stack and only the worn one is ever touched.
		std::vector<Worn> CollectWorn(RE::TESObjectREFR* a_ref)
		{
			std::vector<Worn> found;
			if (!a_ref) {
				return found;
			}
			for (auto& [object, pair] : a_ref->GetInventory()) {
				auto* entryData = pair.second.get();
				if (!entryData || !entryData->extraLists) {
					continue;
				}
				for (auto* xList : *entryData->extraLists) {
					if (xList && xList->GetWorn()) {
						found.push_back({ object, xList });
					}
				}
			}
			return found;
		}

		// E20.1 - what is worn, by NAME and SLOT. A count says how many, never
		// which: "worn 4 -> 4" cannot tell a shield on the copy that the player
		// also wears from one she should not have. Slots are written as the
		// 30-based numbers a modder reads (body 32, shield 39); a weapon has no
		// armour slot and reads "hand". Same walk as CollectWorn, so the list is
		// exactly the set that was counted.
		std::string DescribeWorn(RE::TESObjectREFR* a_ref)
		{
			std::string out;
			for (const auto& w : CollectWorn(a_ref)) {
				if (!w.object) {
					continue;
				}
				std::string slots;
				if (auto* armo = w.object->As<RE::TESObjectARMO>()) {
					const std::uint32_t mask = armo->GetSlotMask().underlying();
					for (std::uint32_t bit = 0; bit < 32; ++bit) {
						if (mask & (1u << bit)) {
							slots += (slots.empty() ? "" : ",") + std::to_string(30 + bit);
						}
					}
					if (slots.empty()) {
						slots = "none";
					}
				} else {
					slots = w.object->IsWeapon() ? "hand" : "n/a";
				}
				out += fmt::format("[{:08X} '{}' slot {}] ", w.object->GetFormID(), w.object->GetName(), slots);
			}
			return out.empty() ? std::string("nothing") : out;
		}

		// E21.1 - is the object equipped in EITHER hand or slot, by the entry and
		// not by its extra lists. CollectWorn above asks each extra list
		// GetWorn(), and ExtraDataList exposes no left-hand variant
		// (ExtraDataList.h:210), so a weapon or shield carried in the left hand
		// can be missing from it. InventoryEntryData::IsWorn(bool a_left) is the
		// header's own two-sided question (InventoryEntryData.h:52-53).
		bool EntryEquipped(const RE::InventoryEntryData* a_entry)
		{
			return a_entry && (a_entry->IsWorn(false) || a_entry->IsWorn(true));
		}

#ifdef LIFECAST_TUNING
		// E21.1 - EVERY stack an actor carries, by name, FormID, count and what
		// the game says about its equipped state; plus what her process holds in
		// each hand. Development build only: the lines are long and a release
		// build needs none of them. An empty name is resolved by form type and
		// editor ID, which is how the 24 nameless stacks of V128 get an answer.
		void DumpInventory(RE::Actor* a_actor, const char* a_who, const char* a_when)
		{
			if (!a_actor) {
				return;
			}
			auto        inv = a_actor->GetInventory();
			std::size_t n = 0;
			spdlog::info("[compare] inventory ({}, {}): {} stacks | weapon state {} | right hand {} | left hand {}", a_when,
				a_who, inv.size(), static_cast<std::uint32_t>(a_actor->GetWeaponState()),
				a_actor->GetEquippedObject(false) ? a_actor->GetEquippedObject(false)->GetName() : "-",
				a_actor->GetEquippedObject(true) ? a_actor->GetEquippedObject(true)->GetName() : "-");
			for (auto& [object, pair] : inv) {
				if (!object) {
					continue;
				}
				auto*             entry = pair.second.get();
				const char*       name = object->GetName();
				const char*       edid = object->GetFormEditorID();
				const std::string type(RE::FormTypeToString(object->GetFormType()));
				std::size_t       xWorn = 0;
				if (entry && entry->extraLists) {
					for (auto* xList : *entry->extraLists) {
						if (xList && xList->GetWorn()) {
							++xWorn;
						}
					}
				}
				spdlog::info("[compare] inventory ({}, {}) #{:02} {:08X} '{}' type {} edid '{}' count {} | IsWorn() {} "
							 "IsWorn(false) {} IsWorn(true) {} | extra lists worn {}",
					a_when, a_who, ++n, object->GetFormID(), name ? name : "", type, edid ? edid : "", pair.first,
					entry && entry->IsWorn(), entry && entry->IsWorn(false), entry && entry->IsWorn(true), xWorn);
			}
			// E21.1 - where the drawn weapons ARE in the scene graph: the
			// attachment nodes the engine hangs a sheathed weapon or a shield on,
			// and what each one holds, so the object in the frame can be named by
			// node and not only by inventory. Read-only.
			if (auto* root = a_actor->Get3D(false)) {
				for (const char* nodeName :
					{ "WeaponBack", "WeaponBow", "WeaponDagger", "WeaponSword", "WeaponAxe", "WeaponMace", "SHIELD", "QUIVER" }) {
					auto* node = root->GetObjectByName(RE::BSFixedString(nodeName));
					auto* asNode = node ? node->AsNode() : nullptr;
					std::string kids;
					std::size_t count = 0;
					if (asNode) {
						auto& children = asNode->GetChildren();
						for (auto* child = children.begin(); child != children.end(); ++child) {
							if (*child) {
								++count;
								const char* childName = (*child)->name.c_str();
								kids += fmt::format("'{}'{} ", childName ? childName : "", (*child)->GetAppCulled() ? "(culled)" : "");
							}
						}
					}
					spdlog::info("[compare] inventory ({}, {}) node {}: {} | children {} {}", a_when, a_who, nodeName,
						node ? (asNode ? "present" : "present, not a node") : "absent", count, kids);
				}
			}
			if (auto* process = a_actor->GetActorRuntimeData().currentProcess) {
				for (const auto& held : process->equippedForms) {
					spdlog::info("[compare] inventory ({}, {}) process.equippedForms: {:08X} '{}' in slot {:08X}", a_when,
						a_who, held.object ? held.object->GetFormID() : 0, held.object ? held.object->GetName() : "",
						held.slot ? held.slot->GetFormID() : 0);
				}
			} else {
				spdlog::info("[compare] inventory ({}, {}): no currentProcess - equippedForms not readable", a_when, a_who);
			}
		}

		// E21.5 - the T-pose is READ, never touched. Whether the graph manager
		// exists, what two locomotion floats say (a standing actor reads Speed
		// 0), and the idle the process last played. One line per actor, once.
		// A variable the graph does not have returns false and is logged so.
		void DumpGraph(RE::Actor* a_actor, const char* a_who)
		{
			if (!a_actor) {
				return;
			}
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			const bool                                       hasManager = a_actor->GetAnimationGraphManager(manager);
			float                                            speed = 0.0f;
			float                                            direction = 0.0f;
			const bool                                       gotSpeed = a_actor->GetGraphVariableFloat(RE::BSFixedString("Speed"), speed);
			const bool gotDirection = a_actor->GetGraphVariableFloat(RE::BSFixedString("Direction"), direction);
			auto*      process = a_actor->GetActorRuntimeData().currentProcess;
			auto*      middle = process ? process->middleHigh : nullptr;
			auto*      idle = middle ? middle->lastIdlePlayed : nullptr;
			spdlog::info("[compare] graph ({}): manager {} | Speed {} ({}) | Direction {} ({}) | lastIdlePlayed {:08X} '{}' | "
						 "process {} middleHigh {}",
				a_who, hasManager && manager ? "present" : "ABSENT", speed, gotSpeed ? "read" : "NOT read", direction,
				gotDirection ? "read" : "NOT read", idle ? idle->GetFormID() : 0, idle ? idle->GetFormEditorID() : "-",
				process ? "present" : "absent", middle ? "present" : "absent");

			// E24.1 - the same read, deeper (all fields from headers read 2026-10-05): is the graph LINKED and ACTIVE,
			// what level does the process hold, which of the flags that drive the graph update are set. Nothing is written.
			const auto  level = a_actor->GetProcessLevel();
			auto*       high = process ? process->high : nullptr;
			auto*       sequencerIdle = high ? high->currentProcessIdle : nullptr;
			const auto& flags = a_actor->GetActorRuntimeData().boolFlags;
			std::size_t graphs = 0;
			int         linked = -1;
			int         active = -1;
			bool        behavior = false;
			if (hasManager && manager) {
				graphs = manager->graphs.size();
				if (graphs > 0 && manager->graphs[0]) {
					if (auto* bg = manager->graphs[0]->behaviorGraph) {
						behavior = true;
						linked = bg->isLinked ? 1 : 0;
						active = bg->isActive ? 1 : 0;
					}
				}
			}
			spdlog::info("[compare] graph+ ({}): processLevel {} | InHigh {} InMiddleHigh {} | graphs {} | behaviorGraph {} "
						 "isLinked {} isActive {} | currentProcessIdle {:08X} | flags ShouldAnimGraphUpdate {} "
						 "ForceOneAnimgraphUpdate {} ForceAnimGraphUpdate {} | AnimationDriven {}",
				a_who, static_cast<int>(level), process && process->InHighProcess(), process && process->InMiddleHighProcess(),
				graphs, behavior ? "present" : "absent/not read", linked, active, sequencerIdle ? sequencerIdle->GetFormID() : 0,
				flags.all(RE::Actor::BOOL_FLAGS::kShouldAnimGraphUpdate), flags.all(RE::Actor::BOOL_FLAGS::kForceOneAnimgraphUpdate),
				flags.all(RE::Actor::BOOL_FLAGS::kForceAnimGraphUpdate), a_actor->IsAnimationDriven());

			// E24.1 - graph variables, by name, tried as bool, int and float; a name the graph does not hold reads
			// false in all three. The names are data (strings of the vanilla behavior graph), not API; a name that
			// reads on one figure and not on the other, or differs, is the finding. Nothing is written.
			static const char* const kNames[] = { "bAnimationDriven", "bIsSynced", "iSyncIdleLocomotion", "iState",
				"IsBeastRace", "IsSneaking", "iLeftHandEquipped", "iRightHandEquipped", "iRightHandType", "iLeftHandType",
				"SpeedSampled", "TurnDelta", "Pitch", "bAllowRotation", "bHeadTrackingOn", "IsAttackReady", "IsFirstPerson",
				"iIsInSneak", "bNoStagger", "bInJumpState" };
			std::string line;
			for (const char* name : kNames) {
				const RE::BSFixedString key(name);
				bool                    b = false;
				std::int32_t            i = 0;
				float                   f = 0.0f;
				if (a_actor->GetGraphVariableBool(key, b)) {
					line += fmt::format(" {}=bool:{}", name, b);
				} else if (a_actor->GetGraphVariableInt(key, i)) {
					line += fmt::format(" {}=int:{}", name, i);
				} else if (a_actor->GetGraphVariableFloat(key, f)) {
					line += fmt::format(" {}=float:{}", name, f);
				}
			}
			spdlog::info("[compare] graph vars ({}), only the names that READ:{}", a_who, line.empty() ? " none" : line);
		}
#endif

		// E19.1 - ask the game to rebuild what an actor WEARS on her body.
		//
		// Boot 94 measured the data and not the body: she read 4 worn, the
		// player's four, and the frame 4.5 s later still showed her own helm and
		// hide. The candidate is Update3DModel, and what it needs is two things,
		// not one:
		//
		//   a process   Actor::Update3DModel does nothing, silently, without a
		//               currentProcess (Actor.cpp:1402-1408). She HAS one: the
		//               process level read kHigh seven times in boot 92 with her
		//               AI off, and this logs it again on THIS figure, which is
		//               not the probe's.
		//   a pending   AIProcess::Update3DModel acts on the flags that
		//   flag        Set3DUpdateFlag wrote into middleHigh->update3DModel, and
		//               a bare call has measured as a no-op on the PLAYER: 0.07 ms
		//               and nothing redrawn. The same call with the flag raised
		//               redraws. So the flag is raised here, kModel and kSkin -
		//               the pair the player's weight already uses (Appearance.cpp)
		//               - and the process is asked directly because the process
		//               is what is being read.
		//
		// What is read back is the pending-flag byte before the raise, after it
		// and after the call. The header places it at offset 311 right after an
		// unnamed byte, and nobody has checked that offset in a running game, so
		// the log says "unverified" beside it: if the byte never moves, that is
		// the first suspect, not the call.
		void Refresh3D(RE::Actor* a_actor, const char* a_who)
		{
			if (a_actor && a_actor == Twin()) {
				BodyStirs();
			}
			auto* process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			if (!process) {
				spdlog::warn("[compare] refresh ({}): NO currentProcess - Update3DModel would do nothing and is not called",
					a_who);
				return;
			}
			auto* middle = process->middleHigh;
			if (!middle) {
				spdlog::warn("[compare] refresh ({}): process present but no middleHigh - Set3DUpdateFlag is a silent "
							 "no-op without it, so nothing is asked",
					a_who);
				return;
			}

			auto*      rootBefore = a_actor->Get3D(false);
			const bool culledBefore = rootBefore && rootBefore->GetAppCulled();
			const auto flagsBefore = static_cast<unsigned>(middle->update3DModel.underlying());
			const auto wornBefore = CollectWorn(a_actor).size();
			process->Set3DUpdateFlag(static_cast<RE::RESET_3D_FLAGS>(
				static_cast<std::uint32_t>(RE::RESET_3D_FLAGS::kModel) | static_cast<std::uint32_t>(RE::RESET_3D_FLAGS::kSkin)));
			const auto flagsRaised = static_cast<unsigned>(middle->update3DModel.underlying());

			const auto t0 = Clock::now();
			process->Update3DModel(a_actor);
			const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

			const auto flagsAfter = static_cast<unsigned>(middle->update3DModel.underlying());
			auto*      rootAfter = a_actor->Get3D(false);
			spdlog::info("[compare] refresh ({}): level {} | pending-flag byte (offset 311, unverified) {:02X} -> raised {:02X} "
						 "-> after the call {:02X} | Update3DModel took {:.3f} ms | root {} | culled {} -> {} | worn {} -> {}",
				a_who, LevelName(a_actor->GetProcessLevel()), flagsBefore, flagsRaised, flagsAfter, ms,
				rootBefore == rootAfter ? "the same node" : (rootAfter ? "a NEW node" : "GONE"), culledBefore,
				rootAfter ? rootAfter->GetAppCulled() : false, wornBefore, CollectWorn(a_actor).size());
		}

		// ----- what is DRAWN on her, by the biped (E22.1) --------------------------
		//
		// The inventory says what she carries. What is attached to her 3D is
		// BipedAnim::objects[slot] (RE/B/BipedAnim.h:47): `item` is the form the
		// slot was built from and `partClone` is the node actually hanging on
		// her. A slot that has a partClone is drawn. Read for the five slots seen
		// on her back in game: shield, sword, dagger, bow, quiver.
		struct BipedSlot
		{
			RE::BIPED_OBJECT slot;
			const char*      name;
		};
		constexpr BipedSlot kBipedSlots[] = {
			{ RE::BIPED_OBJECT::kShield, "shield" },
			{ RE::BIPED_OBJECT::kOneHandSword, "one-hand sword" },
			{ RE::BIPED_OBJECT::kOneHandDagger, "one-hand dagger" },
			{ RE::BIPED_OBJECT::kBow, "bow" },
			{ RE::BIPED_OBJECT::kQuiver, "quiver" },
		};

		bool BipedDrawn(RE::Actor* a_actor, RE::BIPED_OBJECT a_slot)
		{
			auto* biped = a_actor ? a_actor->GetBiped().get() : nullptr;
			return biped && biped->objects[a_slot].partClone != nullptr;
		}

		void DumpBiped(RE::Actor* a_actor, const char* a_who, const char* a_when)
		{
			auto* biped = a_actor ? a_actor->GetBiped().get() : nullptr;
			if (!biped) {
				spdlog::info("[compare] biped ({}, {}): NO biped data (GetBiped() is null)", a_who, a_when);
				return;
			}
			for (const auto& s : kBipedSlots) {
				const auto& o = biped->objects[s.slot];
				spdlog::info("[compare] biped ({}, {}): {} - item {:08X} '{}', partClone {}", a_who, a_when, s.name,
					o.item ? o.item->GetFormID() : 0u, o.item ? o.item->GetName() : "-",
					o.partClone ? "PRESENT (drawn)" : "null");
			}
		}

		// E22.1 - the conserto: a slot drawn on her and not on the player is
		// taken off with Actor::RemoveWeapon (RE/A/Actor.h:348).
		void RemoveStrayDrawn(RE::Actor* a_actor, RE::Actor* a_player, const char* a_why)
		{
			DumpBiped(a_actor, "the second figure", "before RemoveWeapon");
			DumpBiped(a_player, "the player", "before RemoveWeapon");
			std::size_t removed = 0;
			for (const auto& s : kBipedSlots) {
				if (BipedDrawn(a_actor, s.slot) && !BipedDrawn(a_player, s.slot)) {
					spdlog::info("[compare] biped ({}): {} is drawn on her and not on the player - RemoveWeapon", a_why, s.name);
					a_actor->RemoveWeapon(s.slot);
					++removed;
				}
			}
			spdlog::info("[compare] biped ({}): RemoveWeapon called on {} slot(s)", a_why, removed);
			DumpBiped(a_actor, "the second figure", "after RemoveWeapon");
		}

		// E22.2 - hair and skin colour on the figure, with her 3D loaded
		// (RE/A/Actor.h:690 and :693). What is logged is that the calls were
		// made; whether the colour moved is the frame's to say.
		void RefreshLook(RE::Actor* a_actor, const char* a_why)
		{
			if (!a_actor || !a_actor->Is3DLoaded() || !a_actor->Get3D(false)) {
				spdlog::info("[compare] look ({}): her 3D is not loaded - UpdateHairColor/UpdateSkinColor not called", a_why);
				return;
			}
			spdlog::info("[compare] look ({}): UpdateHairColor + UpdateSkinColor on {:08X} ...", a_why, a_actor->GetFormID());
			a_actor->UpdateHairColor();
			a_actor->UpdateSkinColor();
			spdlog::info("[compare] look ({}): returned", a_why);
		}

		// D106: clothes are CONTEXT, so the twin mirrors them. A dressed
		// "before" next to an undressed "after" compares the clothes.
		//
		// It is explicit work and not a flag, because P3 measured that
		// CreateDuplicateForm does not carry what the player is WEARING: at
		// birth the twin had five worn items from her base's defaultOutfit and
		// the player had four from mods, with not one FormID in common and not
		// even the same FormID range. So her own outfit comes off and copies of
		// the player's go on.
		//
		// The player's ExtraDataList is NOT handed over with the object. It is
		// the list that carries tempering, enchantment and charge, and it
		// belongs to the player's stack; pointing a second container at it to
		// make a visual match is not a trade this module makes. The twin wears
		// a plain copy, and a tempered item reads as untempered on her.
		void Dress(const char* a_why, bool a_control = false)
		{
			auto* player = Player();
			auto* actor = Twin();
			auto* equip = RE::ActorEquipManager::GetSingleton();
			if (!player || !actor || !equip) {
				spdlog::warn("[compare] dress ({}): no player, no second figure or no equip manager - nothing done", a_why);
				return;
			}

			// The four trailing arguments are the measurement of boot 93, not a
			// style choice. Their defaults in
			// ActorEquipManager.h:19 and :22 are
			// a_queueEquip = true, a_forceEquip = false, a_playSounds = true,
			// a_applyNow = false - the change is QUEUED and not applied. Boot 93
			// called the three-argument form on this figure and measured the
			// result: her inventory grew by the four pieces (20 stacks -> 24) and
			// what she WORE did not move at all - 5 worn before, 5 worn after,
			// and the capture shows her in her own helm and hide while the player
			// stands beside her in black. Her AI is off (EnableAI(false), which is
			// what keeps her from walking away), so nothing ever drains that
			// queue. The header documents none of these four names, so this is a
			// hypothesis with a number attached and not a known fix: the readback
			// below and the frame are what decide it.
			//   queueEquip false - do not queue it, there is no one to drain it
			//   forceEquip true  - she has no AI to consent
			//   playSounds false - she is scenery, and scenery is silent
			//   applyNow   true  - the whole point
			constexpr bool kNoQueue = false;
			constexpr bool kForce = true;
			constexpr bool kSilent = false;
			constexpr bool kNow = true;

			const auto hers = CollectWorn(actor);
			spdlog::info("[compare] worn by name ({}) - the second figure BEFORE the dress: {}", a_why, DescribeWorn(actor));
#ifdef LIFECAST_TUNING
			DumpInventory(actor, "the second figure", "before the dress");
			DumpInventory(player, "the player", "before the dress");
#endif
			for (const auto& w : hers) {
				if (w.object) {
					equip->UnequipObject(actor, w.object, w.extraList, 1, nullptr, kNoQueue, kForce, kSilent, kNow);
				}
			}

			// What she already carries, read BEFORE the adds. A piece she was
			// handed on an earlier switch-on is still in her bag, and adding it
			// again is what grew her stacks 20 -> 24 in boot 93. The check costs
			// one inventory walk and lets this run on every switch-on, which is
			// what D106 asks for: equal to the player AT THE INSTANT OF
			// REPOINTING, not at the instant she was born.
			const auto  carried = actor->GetInventory();
			const auto  theirs = CollectWorn(player);
			std::size_t asked = 0;
			std::size_t added = 0;
			for (const auto& w : theirs) {
				if (!w.object) {
					continue;
				}
				if (carried.find(w.object) == carried.end()) {
					actor->AddObjectToContainer(w.object, nullptr, 1, nullptr);
					++added;
				}
				equip->EquipObject(actor, w.object, nullptr, 1, nullptr, kNoQueue, kForce, kSilent, kNow);
				++asked;
			}

			// E21.1 - whatever she holds equipped that the PLAYER does not. The
			// two loops above only touch what GetWorn() found, so an item in a
			// hand the extra lists do not describe would survive them. Asked by
			// the entry, in both hands, and compared by object against the
			// player's own equipped set. Before and after are logged: this is
			// the only conserto E21 names, and a count that does not move is a
			// result, not a defect of the caller.
			{
				std::set<RE::TESBoundObject*> playerHolds;
				for (auto& [object, pair] : player->GetInventory()) {
					if (EntryEquipped(pair.second.get())) {
						playerHolds.insert(object);
					}
				}
				std::vector<std::pair<RE::TESBoundObject*, RE::ExtraDataList*>> strays;
				for (auto& [object, pair] : actor->GetInventory()) {
					auto* entryData = pair.second.get();
					if (!object || !EntryEquipped(entryData) || playerHolds.count(object)) {
						continue;
					}
					RE::ExtraDataList* xList = nullptr;
					if (entryData->extraLists) {
						for (auto* candidate : *entryData->extraLists) {
							if (candidate && candidate->GetWorn()) {
								xList = candidate;
								break;
							}
						}
					}
					strays.emplace_back(object, xList);
				}
				spdlog::info("[compare] strays ({}): equipped on her and not on the player: {} (player holds {} equipped)",
					a_why, strays.size(), playerHolds.size());
				for (const auto& [object, xList] : strays) {
					spdlog::info("[compare] strays ({}): unequipping {:08X} '{}'", a_why, object->GetFormID(),
						object->GetName());
					equip->UnequipObject(actor, object, xList, 1, nullptr, kNoQueue, kForce, kSilent, kNow);
				}
				if (!strays.empty()) {
					std::size_t still = 0;
					for (auto& [object, pair] : actor->GetInventory()) {
						if (object && EntryEquipped(pair.second.get()) && !playerHolds.count(object)) {
							++still;
						}
					}
					spdlog::info("[compare] strays ({}): after the unequip {} of them still read equipped", a_why, still);
				}
			}

			// The readback, not the intention: what she is actually wearing
			// after all of that, against what the player wears. The stack count
			// stays in the line because it is how the accumulation above was
			// noticed in the first place - if it climbs again, the `added`
			// number beside it says whether these adds are the cause.
			auto        inv = actor->GetInventory();
			std::size_t nowWorn = 0;
			for (auto& [object, pair] : inv) {
				auto* entryData = pair.second.get();
				if (!entryData || !entryData->extraLists) {
					continue;
				}
				for (auto* xList : *entryData->extraLists) {
					if (xList && xList->GetWorn()) {
						++nowWorn;
					}
				}
			}
			spdlog::info("[compare] dress ({}): took {} off her, asked for {} of the player's {} ({} of them new to "
						 "her bag) - she now reads {} worn, {} inventory stacks",
				a_why, hers.size(), asked, theirs.size(), added, nowWorn, inv.size());

			// E20.1: the two lists side by side, same pass, same walk.
			spdlog::info("[compare] worn by name ({}) - the player: {}", a_why, DescribeWorn(player));
			spdlog::info("[compare] worn by name ({}) - the second figure: {}", a_why, DescribeWorn(actor));
#ifdef LIFECAST_TUNING
			DumpInventory(actor, "the second figure", "after the dress");
			DumpInventory(player, "the player", "after the dress");
			DumpGraph(actor, "the second figure");
			DumpGraph(player, "the player");
#endif

			// E19.1: the data is right, now the body. The player is the control,
			// read by the same fields in the same pass - she has a process
			// nobody doubts, so a refresh that reads differently on the figure
			// says where the figure differs.
			Refresh3D(actor, "the second figure");
			if (a_control) {
				Refresh3D(player, "the player, control");
			}

			// E22.1 and E22.2, after the refresh: what her 3D now shows.
			RemoveStrayDrawn(actor, player, a_why);
			RefreshLook(actor, a_why);
		}

		// ----- the face (E21.3) ---------------------------------------------------
		//
		// Written on the duplicate BEFORE PlaceObjectAtMe, so her first draw
		// already has the player's face. Every field is logged before and after.
		// A pointer member the duplicate shares with the player's base is NOT
		// written (it would write the player); it is logged as shared. Members
		// not confirmed in RE/T/TESNPC.h are not written, nor
		// covered: the player's live tint masks, which live outside
		// the NPC, and the engine's own copy semantics, which no header states.

		const char* FormLabel(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "none";
			}
			const char* name = a_form->GetName();
			return (name && *name) ? name : "(no name)";
		}

		std::uint32_t FormIdOf(const RE::TESForm* a_form)
		{
			return a_form ? a_form->GetFormID() : 0u;
		}

		void CopyFace(RE::TESNPC* a_from, RE::TESNPC* a_to)
		{
			// pointers first: shared or distinct decides what may be written
			spdlog::info("[face] pointers player/copy - headRelatedData {}/{}, faceData {}/{}, headParts {}/{}, tintLayers {}/{}",
				static_cast<const void*>(a_from->headRelatedData), static_cast<const void*>(a_to->headRelatedData),
				static_cast<const void*>(a_from->faceData), static_cast<const void*>(a_to->faceData),
				static_cast<const void*>(a_from->headParts), static_cast<const void*>(a_to->headParts),
				static_cast<const void*>(a_from->tintLayers), static_cast<const void*>(a_to->tintLayers));

			// hair colour and face texture
			if (!a_from->headRelatedData || !a_to->headRelatedData) {
				spdlog::info("[face] headRelatedData: NOT written (player {}, copy {})",
					static_cast<const void*>(a_from->headRelatedData), static_cast<const void*>(a_to->headRelatedData));
			} else if (a_from->headRelatedData == a_to->headRelatedData) {
				spdlog::info("[face] headRelatedData: SHARED with the player's base - not written (hair colour '{}' ({:08X}), face texture '{}')",
					FormLabel(a_from->headRelatedData->hairColor), FormIdOf(a_from->headRelatedData->hairColor),
					FormLabel(a_from->headRelatedData->faceDetails));
			} else {
				// The id beside the name, as the head part lines below do: a name alone
				// cannot say WHICH form this is, and 'HairColor' is both a vanilla colour
				// and the name RaceMenu gives its one mutable one.
				spdlog::info("[face] hairColor: copy '{}' ({:08X}) -> player's '{}' ({:08X})",
					FormLabel(a_to->headRelatedData->hairColor), FormIdOf(a_to->headRelatedData->hairColor),
					FormLabel(a_from->headRelatedData->hairColor), FormIdOf(a_from->headRelatedData->hairColor));
				a_to->SetHairColor(a_from->headRelatedData->hairColor);
				spdlog::info("[face] hairColor: copy now reads '{}' ({:08X})", FormLabel(a_to->headRelatedData->hairColor),
					FormIdOf(a_to->headRelatedData->hairColor));
				spdlog::info("[face] faceDetails: copy '{}' -> player's '{}'", FormLabel(a_to->headRelatedData->faceDetails),
					FormLabel(a_from->headRelatedData->faceDetails));
				a_to->SetFaceTexture(a_from->headRelatedData->faceDetails);
				spdlog::info("[face] faceDetails: copy now reads '{}'", FormLabel(a_to->headRelatedData->faceDetails));
			}

			// head parts, one per player part
			if (!a_from->headParts || !a_to->headParts) {
				spdlog::info("[face] headParts: NOT written (player {}, copy {})",
					static_cast<const void*>(a_from->headParts), static_cast<const void*>(a_to->headParts));
			} else if (a_from->headParts == a_to->headParts) {
				spdlog::info("[face] headParts: SHARED with the player's base - not written ({} parts)", a_from->numHeadParts);
			} else {
				spdlog::info("[face] headParts: player {} parts, copy {} parts", a_from->numHeadParts, a_to->numHeadParts);
				for (std::int8_t i = 0; i < a_from->numHeadParts; ++i) {
					auto* part = a_from->headParts[i];
					if (!part) {
						continue;
					}
					const auto type = part->type.get();
					auto*      had = a_to->GetCurrentHeadPartByType(type);
					// A type can hold several parts (misc does), and ChangeHeadPart
					// REPLACES the first of its type: boot 113 turned the mouth into
					// a collision part that way. A part the copy already lists is
					// left alone.
					bool listed = false;
					for (std::int8_t j = 0; j < a_to->numHeadParts; ++j) {
						listed = listed || a_to->headParts[j] == part;
					}
					if (listed) {
						spdlog::info("[face] headPart type {}: '{}' ({:08X}) already on the copy - not written",
							static_cast<std::uint32_t>(type), FormLabel(part), part->GetFormID());
						continue;
					}
					spdlog::info("[face] headPart type {}: copy '{}' ({:08X}) -> player's '{}' ({:08X})",
						static_cast<std::uint32_t>(type), FormLabel(had), had ? had->GetFormID() : 0u,
						FormLabel(part), part->GetFormID());
					if (had != part) {
						a_to->ChangeHeadPart(part);
					}
					auto* now = a_to->GetCurrentHeadPartByType(type);
					spdlog::info("[face] headPart type {}: copy now reads '{}' ({:08X})",
						static_cast<std::uint32_t>(type), FormLabel(now), now ? now->GetFormID() : 0u);
				}
			}

			// face type and sculpt values
			if (!a_from->faceData || !a_to->faceData) {
				spdlog::info("[face] faceData: NOT written (player {}, copy {})",
					static_cast<const void*>(a_from->faceData), static_cast<const void*>(a_to->faceData));
			} else if (a_from->faceData == a_to->faceData) {
				spdlog::info("[face] faceData: SHARED with the player's base - not written");
			} else {
				std::size_t partsDiffer = 0;
				for (std::size_t i = 0; i < RE::TESNPC::FaceData::Parts::kTotal; ++i) {
					spdlog::info("[face] faceData.parts[{}]: copy {} -> player's {}", i, a_to->faceData->parts[i],
						a_from->faceData->parts[i]);
					if (a_to->faceData->parts[i] != a_from->faceData->parts[i]) {
						++partsDiffer;
					}
					a_to->faceData->parts[i] = a_from->faceData->parts[i];
				}
				std::size_t morphsDiffer = 0;
				for (std::size_t i = 0; i < RE::TESNPC::FaceData::Morphs::kTotal; ++i) {
					if (a_to->faceData->morphs[i] != a_from->faceData->morphs[i]) {
						++morphsDiffer;
						spdlog::info("[face] faceData.morphs[{}]: copy {:.4f} -> player's {:.4f}", i, a_to->faceData->morphs[i],
							a_from->faceData->morphs[i]);
					}
					a_to->faceData->morphs[i] = a_from->faceData->morphs[i];
				}
				std::size_t partsAfter = 0, morphsAfter = 0;
				for (std::size_t i = 0; i < RE::TESNPC::FaceData::Parts::kTotal; ++i) {
					partsAfter += a_to->faceData->parts[i] == a_from->faceData->parts[i];
				}
				for (std::size_t i = 0; i < RE::TESNPC::FaceData::Morphs::kTotal; ++i) {
					morphsAfter += a_to->faceData->morphs[i] == a_from->faceData->morphs[i];
				}
				spdlog::info("[face] faceData: {} of {} parts and {} of {} morphs differed; after the write {} and {} equal the player's",
					partsDiffer, static_cast<int>(RE::TESNPC::FaceData::Parts::kTotal), morphsDiffer,
					static_cast<int>(RE::TESNPC::FaceData::Morphs::kTotal), partsAfter, morphsAfter);
			}

			// skin tint colour, held by value
			spdlog::info("[face] bodyTintColor: copy ({},{},{},{}) -> player's ({},{},{},{})", a_to->bodyTintColor.red,
				a_to->bodyTintColor.green, a_to->bodyTintColor.blue, a_to->bodyTintColor.alpha, a_from->bodyTintColor.red,
				a_from->bodyTintColor.green, a_from->bodyTintColor.blue, a_from->bodyTintColor.alpha);
			a_to->bodyTintColor = a_from->bodyTintColor;

			// tint layers
			if (!a_from->tintLayers || !a_to->tintLayers) {
				spdlog::info("[face] tintLayers: NOT written (player {}, copy {})",
					static_cast<const void*>(a_from->tintLayers), static_cast<const void*>(a_to->tintLayers));
			} else if (a_from->tintLayers == a_to->tintLayers) {
				spdlog::info("[face] tintLayers: SHARED with the player's base - not written ({} layers)", a_from->tintLayers->size());
			} else if (a_from->tintLayers->size() != a_to->tintLayers->size()) {
				spdlog::info("[face] tintLayers: NOT written - sizes differ (player {}, copy {})", a_from->tintLayers->size(),
					a_to->tintLayers->size());
			} else {
				for (std::uint32_t i = 0; i < a_from->tintLayers->size(); ++i) {
					auto* src = (*a_from->tintLayers)[i];
					auto* dst = (*a_to->tintLayers)[i];
					if (!src || !dst || src == dst) {
						spdlog::info("[face] tintLayers[{}]: NOT written (player {}, copy {})", i, static_cast<const void*>(src),
							static_cast<const void*>(dst));
						continue;
					}
					spdlog::info("[face] tintLayers[{}]: index {} color ({},{},{},{}) preset {} interp {} -> index {} color ({},{},{},{}) preset {} interp {}",
						i, dst->tintIndex, dst->tintColor.red, dst->tintColor.green, dst->tintColor.blue, dst->tintColor.alpha,
						dst->preset, dst->interpolationValue, src->tintIndex, src->tintColor.red, src->tintColor.green,
						src->tintColor.blue, src->tintColor.alpha, src->preset, src->interpolationValue);
					dst->tintColor = src->tintColor;
					dst->tintIndex = src->tintIndex;
					dst->preset = src->preset;
					dst->interpolationValue = src->interpolationValue;
				}
			}

			// weight and height, by value
			spdlog::info("[face] weight: copy {:.2f} -> player's {:.2f}; height: copy {:.4f} -> player's {:.4f}", a_to->weight,
				a_from->weight, a_to->height, a_from->height);
			a_to->weight = a_from->weight;
			a_to->height = a_from->height;
			spdlog::info("[face] not covered: the player's live tint masks (outside the NPC), originalRace, faceNPC, outfits, "
						 "the engine's own copy semantics");
		}

		// ----- the body (E21.2) ---------------------------------------------------
		//
		// The player's body lives in morphs held by SKEE per REFERENCE, not in
		// her base record, so CreateDuplicateForm does not carry it and the
		// figure is born with none. Written here under the same name and key the
		// player's were read with. A third party's key sums when it is written
		// from outside (why sliders go through RaceMenu's film, D243); that is about the PLAYER,
		// who already holds a value under it. Whether it reaches a reference
		// that holds none is what the counts below measure.

		std::size_t MorphMatches(const std::vector<Core::SkeeLink::MorphValue>& a_a,
			const std::vector<Core::SkeeLink::MorphValue>& a_b)
		{
			std::size_t same = 0;
			for (const auto& x : a_a) {
				for (const auto& y : a_b) {
					if (x.name == y.name && x.key == y.key && std::abs(x.value - y.value) < 0.0005f) {
						++same;
						break;
					}
				}
			}
			return same;
		}

		// Reads the player's table and writes it onto her reference. Needs only the
		// reference, not the body; applying waits for the body (ApplyBody).
		void CopyBody(RE::Actor* a_figure)
		{
			auto* player = Player();
			if (!player || !a_figure) {
				return;
			}
			std::vector<Core::SkeeLink::MorphValue> mine;
			std::vector<Core::SkeeLink::MorphValue> hers;
			std::vector<Core::SkeeLink::MorphValue> after;
			std::size_t                             written = 0;
			const bool                              readMine = Core::SkeeLink::ReadBodyMorphs(player, mine);
			const bool                              readHers = Core::SkeeLink::ReadBodyMorphs(a_figure, hers);
			const bool wrote = readMine && !mine.empty() && Core::SkeeLink::WriteBodyMorphs(a_figure, mine, written);
			const bool readAfter = Core::SkeeLink::ReadBodyMorphs(a_figure, after);
			spdlog::info("[compare] body: the player holds {} morph values (read {}), the second figure held {} before "
						 "(read {}), {} SetMorph calls (wrote {}), she reads {} after (read {}) of which {} equal the "
						 "player's by name, key and value",
				mine.size(), readMine, hers.size(), readHers, written, wrote, after.size(), readAfter,
				MorphMatches(mine, after));
			g_bodySnapshot = std::move(mine);
			g_bodyPending = wrote;
		}

#ifdef LIFECAST_TUNING
		// E22.3 - the RaceMenu's own route: SavePreset on the player, LoadPreset on
		// the figure (kPresetApplyAll). Two gates. (1) The Preset interface must
		// answer; it answered null once, and then this logs and stops. (2) The
		// header warns that LoadPreset may write the actor's TESNPC, so it is
		// called ONLY when the figure's base is provably not the player's: pointer
		// and FormID of both are logged first, and equal means no call.
		void PresetRoute(const char* a_why)
		{
			auto* player = Player();
			auto* actor = Twin();
			if (!player || !actor || !actor->Get3D(false)) {
				spdlog::info("[preset] ({}): no player, or her 3D is not there - not called", a_why);
				return;
			}
			if (!Core::SkeeLink::PresetReady()) {
				spdlog::info("[preset] ({}): the Preset interface is NOT reachable - the item stops here", a_why);
				return;
			}
			auto*      mine = player->GetActorBase();
			auto*      hers = actor->GetActorBase();
			const bool distinct = mine && hers && mine != hers && mine->GetFormID() != hers->GetFormID();
			spdlog::info("[preset] ({}): player base {} {:08X}, her base {} {:08X} - {}", a_why, static_cast<const void*>(mine),
				mine ? mine->GetFormID() : 0u, static_cast<const void*>(hers), hers ? hers->GetFormID() : 0u,
				distinct ? "distinct" : "NOT distinct, LoadPreset is NOT called");
			if (!distinct) {
				return;
			}
			const char* file = "SKSE\\Plugins\\CharGen\\Exported\\lifecast-e22.jslot";
			const char* tint = "Textures\\CharGen\\Exported\\lifecast-e22.dds";
			const bool  saved = Core::SkeeLink::SavePreset(player, file, tint);
			spdlog::info("[preset] ({}): SavePreset on the player returned {}", a_why, saved);
			if (!saved) {
				return;
			}
			const bool loaded = Core::SkeeLink::LoadPreset(actor, file, tint);
			spdlog::info("[preset] ({}): LoadPreset on the figure returned {}", a_why, loaded);
		}
#endif

		// E23 - the face by the RaceMenu's own Papyrus natives, the route the Preset
		// panel already uses (Preset\Save.cpp, Preset\Load.cpp): CharGen.
		// SaveCharacterPreset(player, file), and when it answers,
		// CharGen.LoadCharacterPresetEx(figure, file, hairColor, -1). The sculpt
		// and the extended face sliders live in SKEE keyed by the TESNPC pointer
		// and are not reachable any other way (the "Preset" C++ interface answers
		// null). LoadCharacterPresetEx writes the figure's TESNPC, so it is called
		// ONLY when that base is provably not the player's. The file is the panel's
		// own preview slot (Library::kPreviewName), so no preset appears in the list.
		void FaceLoaded(const char* a_why, std::uint32_t a_run);

		// True when the figure that call was made for has been let go: whatever it
		// did, it did to her, and only the wait for her body is moved.
		bool LetGoSince(std::uint32_t a_run, const char* a_what)
		{
			if (a_run == g_figureRun) {
				return false;
			}
			LeavingStir();
			spdlog::info("[face-preset] {} for a figure already let go - nothing is done with it", a_what);
			return true;
		}

		class FaceLoadDone : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit FaceLoadDone(std::uint32_t a_run) :
				_run(a_run)
			{}

			void operator()(RE::BSScript::Variable a_result) override
			{
				const bool value = a_result.IsBool() && a_result.GetBool();
				spdlog::info("[face-preset] LoadCharacterPresetEx returned (bool {}, value {})", a_result.IsBool(), value);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([run = _run]() { FaceLoaded("the preset load returned", run); });
				}
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::uint32_t _run;
		};

		void FaceLoaded(const char* a_why, std::uint32_t a_run)
		{
			if (LetGoSince(a_run, "the load returned")) {
				return;
			}
			{
				auto* p = Player() ? Player()->GetActorBase() : nullptr;
				auto* c = Twin() ? Twin()->GetActorBase() : nullptr;
				spdlog::info("[face-preset] ({}): player morphs[0] {:.4f}, copy morphs[0] {:.4f}", a_why,
					p && p->faceData ? p->faceData->morphs[0] : 0.0f, c && c->faceData ? c->faceData->morphs[0] : 0.0f);
			}
			RefreshLook(Twin(), a_why);
			g_faceBusy = false;
			g_faceReadyAt = Clock::now() + kSettle;
		}

		// F50 - the copy is the player of the instant the comparison was turned on.
		// The preset route goes through the Papyrus queue: SaveCharacterPreset reads
		// the player WHEN IT RUNS, and with the queue stalled that can be long after
		// the switch-on, by which time the player may have taken another preset from
		// RaceMenu. The Load would then put THAT face on the copy. So the face is
		// copied directly at the instant (CopyFace, no sculpt), a stamp of the
		// player's record is taken with it, and the Load - which brings the sculpt
		// and the extended sliders in - is dispatched only if the stamp still holds
		// when the Save returns. Not covered: a change held only by SKEE (sculpt,
		// extended sliders) that leaves the record alone.
		std::uint64_t g_faceStamp = 0;

		std::uint64_t FaceStamp(RE::TESNPC* a_npc)
		{
			std::uint64_t h = 0xcbf29ce484222325ull;
			const auto mix = [&h](const void* a_data, std::size_t a_size) {
				const auto* b = static_cast<const unsigned char*>(a_data);
				for (std::size_t i = 0; i < a_size; ++i) {
					h ^= b[i];
					h *= 0x100000001b3ull;
				}
			};
			if (!a_npc) {
				return h;
			}
			const auto id = [&mix](const RE::TESForm* a_form) {
				const auto v = a_form ? a_form->GetFormID() : 0u;
				mix(&v, sizeof(v));
			};
			const auto sex = static_cast<int>(a_npc->GetSex());
			mix(&sex, sizeof(sex));
			id(a_npc->race);
			mix(&a_npc->weight, sizeof(a_npc->weight));
			mix(&a_npc->height, sizeof(a_npc->height));
			mix(&a_npc->bodyTintColor, sizeof(a_npc->bodyTintColor));
			if (a_npc->headRelatedData) {
				id(a_npc->headRelatedData->hairColor);
				id(a_npc->headRelatedData->faceDetails);
			}
			mix(&a_npc->numHeadParts, sizeof(a_npc->numHeadParts));
			if (a_npc->headParts) {
				for (std::int8_t i = 0; i < a_npc->numHeadParts; ++i) {
					id(a_npc->headParts[i]);
				}
			}
			if (a_npc->faceData) {
				mix(a_npc->faceData->parts, sizeof(a_npc->faceData->parts));
				mix(a_npc->faceData->morphs, sizeof(a_npc->faceData->morphs));
			}
			if (a_npc->tintLayers) {
				for (auto* layer : *a_npc->tintLayers) {
					if (layer) {
						mix(&layer->tintIndex, sizeof(layer->tintIndex));
						mix(&layer->tintColor, sizeof(layer->tintColor));
						mix(&layer->preset, sizeof(layer->preset));
						mix(&layer->interpolationValue, sizeof(layer->interpolationValue));
					}
				}
			}
			return h;
		}

#ifdef LIFECAST_TUNING
		// Development build only (E32 P2): the Save is dispatched this many ms late, as
		// a stalled queue would run it, and the guard can be switched off to see what
		// the same sequence did before it. "e32-f50" { "delay": ms, "guard": bool }.
		std::atomic<int>  g_saveDelayMs{ 0 };
		std::atomic<bool> g_guardOff{ false };
#endif

		void FaceLoadStart(std::uint32_t a_run)
		{
			if (LetGoSince(a_run, "the save returned")) {
				return;
			}
			auto* player = Player();
			auto* actor = Twin();
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!player || !actor || !vm || !actor->Get3D(false)) {
				spdlog::info("[face-preset] no player, figure 3D or VM - the load is not dispatched");
				g_faceBusy = false;
				return;
			}
			{
				auto*      pn = player->GetActorBase();
				const auto now = FaceStamp(pn);
				const bool held = now == g_faceStamp;
				const float m0 = pn && pn->faceData ? pn->faceData->morphs[0] : 0.0f;
				auto*       tb = actor->GetActorBase();
				const float c0 = tb && tb->faceData ? tb->faceData->morphs[0] : 0.0f;
#ifdef LIFECAST_TUNING
				const bool off = g_guardOff.load();
#else
				const bool off = false;
#endif
				spdlog::info("[face-preset] stamp of the player at the switch-on {:016x}, now {:016x}: {}; player morphs[0] {:.4f}, "
							 "copy morphs[0] {:.4f}{}",
					g_faceStamp, now, held ? "HELD" : "CHANGED", m0, c0, off ? " (guard OFF, development build)" : "");
				if (!held && !off) {
					spdlog::warn("[face-preset] the player changed between the switch-on and the Save returning - the Load is NOT "
								 "dispatched: the copy keeps the face it had at the switch-on");
					FaceLoaded("the load was not dispatched, the player changed", a_run);
					return;
				}
			}
			auto*      mine = player->GetActorBase();
			auto*      hers = actor->GetActorBase();
			const bool distinct = mine && hers && mine != hers && mine->GetFormID() != hers->GetFormID();
			spdlog::info("[face-preset] player base {} {:08X}, her base {} {:08X} - {}", static_cast<const void*>(mine),
				mine ? mine->GetFormID() : 0u, static_cast<const void*>(hers), hers ? hers->GetFormID() : 0u,
				distinct ? "distinct" : "NOT distinct, the load is NOT dispatched");
			if (!distinct) {
				g_faceBusy = false;
				return;
			}
			auto*                                                    hair = Core::RaceMenuSync::HairColorForm();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new FaceLoadDone(a_run));
			auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(actor), std::string(Preset::Library::kPreviewName),
				static_cast<RE::BGSColorForm*>(hair), std::int32_t(-1));
			const bool sent = vm->DispatchStaticCall("CharGen", "LoadCharacterPresetEx", args, callback);
			spdlog::info("[face-preset] CharGen.LoadCharacterPresetEx(figure {:08X}, \"{}\", hair {}, -1) dispatched: {}",
				actor->GetFormID(), Preset::Library::kPreviewName, hair ? "RaceMenu's" : "NONE", sent);
			g_faceBusy = sent;
		}

		class FaceSaveDone : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit FaceSaveDone(std::uint32_t a_run) :
				_run(a_run)
			{}

			void operator()(RE::BSScript::Variable) override
			{
				spdlog::info("[face-preset] SaveCharacterPreset returned");
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([run = _run]() { FaceLoadStart(run); });
				}
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::uint32_t _run;
		};

		void FaceByPresetSave(const char* a_why);

		void FaceByPreset(const char* a_why)
		{
			auto* player = Player();
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!player || !vm) {
				spdlog::info("[face-preset] ({}): no player or VM", a_why);
				return;
			}
			// The face of the instant goes onto the copy directly, and the stamp is taken
			// with it (see FaceStamp). The Save and the Load below only add what a
			// direct copy cannot carry.
			g_faceStamp = FaceStamp(player->GetActorBase());
#ifdef LIFECAST_TUNING
			const bool guarded = !g_guardOff.load();
#else
			const bool guarded = true;
#endif
			if (guarded) {
				if (auto* twin = Twin(); twin && twin->GetActorBase() && player->GetActorBase() &&
										 twin->GetActorBase() != player->GetActorBase()) {
					CopyFace(player->GetActorBase(), twin->GetActorBase());
					RefreshLook(twin, "the face of the switch-on");
				}
			}
#ifdef LIFECAST_TUNING
			if (const int delay = g_saveDelayMs.exchange(0); delay > 0) {
				spdlog::warn("[face-preset] ({}): the Save is held {} ms before it is dispatched, as a stalled queue would "
							 "(development build); stamp {:016x}",
					a_why, delay, g_faceStamp);
				std::thread([delay]() {
					std::this_thread::sleep_for(std::chrono::milliseconds(delay));
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { FaceByPresetSave("after the simulated stall"); });
					}
				}).detach();
				return;
			}
#endif
			FaceByPresetSave(a_why);
		}

		void FaceByPresetSave(const char* a_why)
		{
			auto* player = Player();
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!player || !vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new FaceSaveDone(g_figureRun));
			auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(player), std::string(Preset::Library::kPreviewName));
			const bool sent = vm->DispatchStaticCall("CharGen", "SaveCharacterPreset", args, callback);
			spdlog::info("[face-preset] ({}): CharGen.SaveCharacterPreset(player, \"{}\") dispatched: {}", a_why,
				Preset::Library::kPreviewName, sent);
			g_faceBusy = sent;
		}

		// Once her body is loaded: ApplyBodyMorphs then UpdateModelWeight. The
		// readback of the call says it was made; only the frame says the body
		// changed (V127).
		void ApplyBody(const char* a_why)
		{
			if (!g_bodyPending) {
				return;
			}
			auto* actor = Twin();
			if (!actor || !actor->Get3D(false)) {
				return;  // not yet - still pending
			}
			g_bodyPending = false;
			spdlog::info("[compare] body ({}): ApplyBodyMorphs + UpdateModelWeight(immediate) on {:08X} ...", a_why,
				actor->GetFormID());
			// E23: the body's SHAPE also lives in node transforms (the panel's body
			// scales and any other mod's), held by SKEE per reference. They go over
			// first, under the same node and key, so the apply below sees them.
			if (auto* player = Player(); player && player->GetActorBase()) {
				const bool                           female = player->GetActorBase()->GetSex() == RE::SEX::kFemale;
				Core::SkeeLink::NodeCopyCounts read, wrote;
				const bool                           copied = Core::SkeeLink::CopyNodeTransforms(player, actor, female, read, wrote);
				spdlog::info("[compare] nodes ({}): player holds {} scales, {} positions, {} rotations, {} scale modes (female {}) - "
							 "copied {}; written {} / {} / {} / {}",
					a_why, read.scales, read.positions, read.rotations, read.modes, female, copied, wrote.scales, wrote.positions,
					wrote.rotations, wrote.modes);
			}
			const bool done = Core::SkeeLink::ApplyBodyMorphs(actor);
			spdlog::info("[compare] body ({}): returned, called {}", a_why, done);
		}

		// ----- born, parked, fetched, shown ---------------------------------------

		// Culls her root node, which is what makes the comparison cost nothing
		// while it is off: a culled node is not drawn and its subgraph is not
		// walked, so animation, skinning and SMP all stop there (D104).
		void Park(const char* a_why)
		{
			auto* actor = Twin();
			if (!actor) {
				g_cull = false;
				return;
			}
			auto* root = actor->Get3D(false);
			if (!root) {
				// Her body is not there yet - she was placed this frame. The
				// tick culls her on the first one that has a body, and the gap
				// between the two is logged, because that gap is exactly how
				// long a copy of the player is visible standing in the world.
				g_cull = true;
				spdlog::info("[compare] park ({}): no 3D yet - she is culled on the first tick that has one", a_why);
				return;
			}
			root->SetAppCulled(true);
			g_cull = false;
			spdlog::info("[compare] park ({}): SetAppCulled(true) on {:08X} - GetAppCulled reads back {}", a_why,
				actor->GetFormID(), root->GetAppCulled());
		}

		double AsideOf(RE::TESObjectREFR* a_ref)
		{
			const auto hers = a_ref->GetPosition();
			const auto mine = Player()->GetPosition();
			return WaitSpot::Apart({ hers.x, hers.y }, { mine.x, mine.y });
		}

		// Sends her to the waiting spot: beside the player, at the player's height,
		// in the cell she is in. By the same SetPosition Place() uses; her 3D, when
		// there is one, follows.
		void Wait(const char* a_why)
		{
			auto* player = Player();
			auto* ref = TwinRef();
			if (!player || !ref) {
				return;
			}
			double     x = 0.0;
			double     y = 0.0;
			const bool framed = Panel::Stage::PairRight(x, y);
			const auto screen = WaitSpot::Flat{ x, y };
			const auto right = WaitSpot::Right(framed ? &screen : nullptr, player->GetAngleZ());
			const auto at = player->GetPosition();
			auto*      cell = player->GetParentCell();
			const auto flat = WaitSpot::Spot({ at.x, at.y }, right, cell && cell->IsExteriorCell());
			const auto spot = RE::NiPoint3(static_cast<float>(flat.x), static_cast<float>(flat.y), at.z);
			const auto from = ref->GetPosition();
			const auto before = CellOf(ref);
			ref->SetPosition(spot);
			auto* root = ref->Is3DLoaded() ? ref->Get3D() : nullptr;
			if (root) {
				ref->Update3DPosition(true);
			}
			g_waitZ = at.z;
			g_waits = true;
			spdlog::info("[compare] wait ({}): was at {}, asked {} by {}, reads {} - {:.1f} from the player to the side | 3D {} | cell "
						 "{:08X} -> {:08X}",
				a_why, P(from), P(spot), framed ? "the view" : "the heading", P(ref->GetPosition()), AsideOf(ref),
				root ? (root->GetAppCulled() ? "loaded, culled" : "loaded, not culled") : "not loaded", before, CellOf(ref));
		}

		// Every tick, with the comparison off and until her Disable: she stays away
		// from the player. Two positions read, and no log line unless something is
		// wrong - and then a counted few per opening.
		void WatchWait()
		{
			if (g_on || !g_waits || g_hidden) {
				return;
			}
			auto* ref = TwinRef();
			if (!ref || ref->IsDisabled() || !TwinHere()) {
				return;
			}
			const auto apart = AsideOf(ref);
			switch (g_wait.Look(apart, Clock::now())) {
			case WaitSpot::Act::kReturn:
				spdlog::warn("[compare] wait: she is {:.1f} from the player with the comparison off - sent back, {} of {} this opening",
					apart, g_wait.returns, WaitSpot::kReturns);
				Wait("too close");
				break;
			case WaitSpot::Act::kGaveUp:
				spdlog::warn("[compare] wait: she is {:.1f} from the player again and the {} returns of this opening are spent - "
							 "left there",
					apart, WaitSpot::kReturns);
				break;
			default:
				break;
			}
			if (const auto z = ref->GetPositionZ(); g_wait.Dropped(z, g_waitZ)) {
				spdlog::warn("[compare] wait: her height reads {:.1f} and she was sent to {:.1f} - no floor there?", z, g_waitZ);
			}
		}

		bool Make(const char* a_when)
		{
			auto* player = Player();
			if (!player) {
				g_why = "there is no player yet";
				return false;
			}
			auto* cell = player->GetParentCell();
			if (!cell) {
				g_why = "the player is not in a room yet";
				return false;
			}
			if (!player->Is3DLoaded()) {
				g_why = "the player's own body is not loaded yet";
				return false;
			}
			auto* base = player->GetActorBase();
			if (!base) {
				g_why = "the player has no actor base";
				return false;
			}

			// faceNPC is deliberately NOT pointed at the player's base. The
			// plain duplicate came back with its OWN face data and its head
			// drew (boot 80); the one time the trick ran, the game went down
			// within a second (boot 76) and the cause was never attributed. The
			// cheapest correct move is not to call it.
			//
			// Every risky call is fenced by a log line on both sides, so a CTD
			// names the call that took it rather than the session.
			spdlog::info("[compare] {}: CreateDuplicateForm(true, nullptr) on the player's base {:08X} ...", a_when,
				base->GetFormID());
			auto* dupForm = base->CreateDuplicateForm(true, nullptr);
			spdlog::info("[compare] {}: CreateDuplicateForm returned {}", a_when, dupForm ? "a form" : "NULL");
			auto* dup = dupForm ? dupForm->As<RE::TESNPC>() : nullptr;
			if (!dup) {
				g_why = "the game would not copy the player's character";
				spdlog::warn("[compare] {}: no duplicate - the comparison is not available", a_when);
				return false;
			}

			// E28: a copy is the player as she is NOW, sex and race included. The
			// duplicate is read back against the base it came from; a difference is
			// written over and logged, so the log says whether the engine carried
			// them (a female head on a male body was seen in game).
			{
				const bool pf = base->GetSex() == RE::SEX::kFemale;
				const bool df = dup->GetSex() == RE::SEX::kFemale;
				spdlog::info("[e28] {}: duplicate sex {} / player base sex {}; race {:08X} / {:08X}", a_when, df ? 1 : 0, pf ? 1 : 0,
					FormIdOf(dup->race), FormIdOf(base->race));
				if (df != pf) {
					dup->SetActorBaseFlag(RE::ACTOR_BASE_DATA::Flag::kFemale, pf, false);
					spdlog::info("[e28] {}: duplicate sex was wrong - written, now reads {}", a_when,
						dup->GetSex() == RE::SEX::kFemale ? 1 : 0);
				}
				if (dup->race != base->race) {
					dup->race = base->race;
					spdlog::info("[e28] {}: duplicate race was wrong - written, now {:08X}", a_when, FormIdOf(dup->race));
				}
			}
			g_bases.push_back(dup);
			g_previewed = false;
			g_faceBusy = false;
			g_partsDue = PartsDue::kNo;
			{
				std::scoped_lock lock(g_keepOutLock);
				g_keepOutBases.insert(dup);
			}

			// E22.1, prevention: her own outfit and bag are the source of the
			// shield, bow and dagger on her back. Assigned on the DUPLICATE only,
			// by plain assignment (no change flag, so nothing of it is save data).
			// numContainerObjects is zeroed without freeing the array: whether
			// CreateDuplicateForm gave her a copy of it or shares the player's is
			// not stated by any header, and a free would be the wrong call in the
			// second case. The pointers are logged so the log says which it was.
			spdlog::info("[face] defaultOutfit: copy {:08X} '{}' (player {:08X}) -> none; containerObjects player {} / copy {}, "
						 "copy had {} entries -> 0",
				dup->defaultOutfit ? dup->defaultOutfit->GetFormID() : 0u, FormLabel(dup->defaultOutfit),
				base->defaultOutfit ? base->defaultOutfit->GetFormID() : 0u,
				static_cast<const void*>(base->containerObjects), static_cast<const void*>(dup->containerObjects),
				dup->numContainerObjects);
			dup->defaultOutfit = nullptr;
			dup->numContainerObjects = 0;

			// E21.3: the face, on the duplicate, before she is born.
			CopyFace(base, dup);

			// forcePersist false: nothing of her is written to the save, which
			// is the whole of what Compare.h declares about surviving a load.
			spdlog::info("[compare] {}: PlaceObjectAtMe({:08X}, persist=false) ...", a_when, dup->GetFormID());
			auto placed = player->PlaceObjectAtMe(dup, false);
			spdlog::info("[compare] {}: PlaceObjectAtMe returned {}", a_when, placed ? "a reference" : "NULL");
			if (!placed) {
				g_why = "the game would not place the copy in this room";
				return false;
			}

			g_base = dup;
			g_twin = placed->CreateRefHandle();
			g_made.push_back(g_twin);
			{
				std::scoped_lock lock(g_keepOutLock);
				g_keepOut.insert(placed->GetFormID());
			}
			g_hidden = false;
			g_hidePending = false;
			g_cellId = CellOf(placed.get());
			// In this same tick, before she has a body: PlaceObjectAtMe puts her on
			// the player.
			Wait("just born");
			g_bornInMenu = Session::MenuOpen();
			g_bornAt = Clock::now();
			g_bodyUntil = g_bornAt + kSettle;
			g_why.clear();

			// She walked 368,3 units during a 26 s wait in boot 80 and made
			// four captures measure nothing. The AI goes off before anything
			// else is asked of her.
			if (auto* actor = placed->As<RE::Actor>()) {
				actor->EnableAI(false);
				spdlog::info("[compare] {}: EnableAI(false) - IsAIEnabled reads back {}", a_when, actor->IsAIEnabled());
			}

			// E21.2: the body, by reference, while her 3D is still arriving.
			CopyBody(placed->As<RE::Actor>());

			spdlog::info("[compare] {}: DONE - base {:08X}, reference {:08X} at {} in cell {:08X}, 3D {}, born with "
						 "the menu {}",
				a_when, dup->GetFormID(), placed->GetFormID(), P(placed->GetPosition()), g_cellId,
				placed->Is3DLoaded() ? "LOADED" : "not loaded", g_bornInMenu ? "OPEN" : "closed");

			// E19, gate 1: the process level of THIS figure, at the instant of
			// birth. It is read again once her body is there (the tick, and the
			// refresh), because a process can appear after the 3D does.
			spdlog::info("[compare] {}: process readback at birth - {}", a_when, Read(Twin()));

			Park("just born");

			// Born with the menu closed, she is not wanted until the next opening.
			// Born with it open (the first-opening path), she is wanted NOW and
			// goes when the editor closes.
			if (!Session::MenuOpen()) {
				g_hidePending = true;
				g_settleUntil = Clock::now() + kSettle;
			}
			return true;
		}

		// Puts her where the framing rule is going to look for her. Same cell,
		// always: the move between cells is the one boot 92 measured as not
		// coming back, and moving her WITHIN the cell with the menu open is the
		// one boot 80 measured as keeping her in the visible set, seven of
		// seven.
		bool Place()
		{
			auto* player = Player();
			auto* actor = Twin();
			if (!player || !actor) {
				g_why = "there is no second figure";
				return false;
			}
			if (!TwinHere()) {
				g_why = "the second figure was left in another room - close the editor and open it again here";
				spdlog::warn("[compare] place: she is in cell {:08X}, the player in {:08X} - she is NOT moved between "
							 "cells (boot 92: she does not draw again)",
					CellOf(actor), CellOf(player));
				return false;
			}
			RE::NiPoint3 spot;
			if (!Panel::Stage::PairSpot(spot)) {
				g_why = "the view has not been measured yet";
				spdlog::warn("[compare] place: Stage has no kept frame - nothing to be beside");
				return false;
			}

			auto*      ref = TwinRef();
			const auto shift = Panel::Stage::PairShiftNow();
			spdlog::info("[compare] place: MoveTo(player), then {} - she was at {}, turn kept {:+.1f} deg, moved kept "
						 "across {:+.1f} depth {:+.1f}",
				P(spot), P(ref->GetPosition()), static_cast<double>(g_turn) * 180.0 / 3.14159265358979323846,
				shift.across, shift.depth);
			ref->MoveTo(player);
			ref->SetPosition(spot);
			auto heading = player->GetAngle();
			heading.z += g_turn;
			ref->SetAngle(heading);
			ref->Update3DPosition(true);
			spdlog::info("[compare] place: she reads {} - {:.1f} from the player, 3D {}", P(ref->GetPosition()),
				player->GetPosition().GetDistance(ref->GetPosition()), ref->Is3DLoaded() ? "LOADED" : "not loaded");
			return true;
		}

		// Uncull, and read the flag back. Nothing here claims she is ON SCREEN:
		// boot 92 measured that no field read so far separates "drawn" from
		// "present and not culled" - the same three values came back with her
		// visible and with her invisible. This reports what was called and what
		// was read, and the eye does the rest.
		bool Show()
		{
			auto* actor = Twin();
			auto* root = actor ? actor->Get3D(false) : nullptr;
			if (!root) {
				g_why = "the second figure has no body loaded in this room";
				spdlog::warn("[compare] show: no 3D to uncull{}",
					g_bornInMenu ? " - she was born with the menu already OPEN, and a figure born that way has been "
								   "seen drawing in this same cell, so the cause is still open"
								 : "");
				return false;
			}
			root->SetAppCulled(false);
			spdlog::info("[compare] show: SetAppCulled(false) on {:08X} - GetAppCulled reads back {} | 3D {} | at {}",
				actor->GetFormID(), root->GetAppCulled(), actor->Is3DLoaded() ? "LOADED" : "not loaded",
				P(actor->GetPosition()));
			return true;
		}

		// ----- gone (E19) ---------------------------------------------------------
		//
		// The requirement, verbatim: after she leaves the panel she must
		// vanish - not stay in the world, not be interactable, not walk away, not
		// exist to the player's eyes. Park() only culls her node, and boot 107
		// showed what that leaves: a culled actor is still standing there, with
		// her collision, her name over the crosshair and her dialogue.
		//
		// Two calls, and each is read back:
		//   Disable()               takes the reference out of the world.
		//   SetActivationBlocked()  belt and braces for the case Disable leaves
		//                           her targetable.
		// SetDelete is NOT among them, and it is the one that is measured to
		// crash (V099). Disable() alone has never been isolated: V099 tested it
		// together with SetDelete. The first Disable() therefore waits until her
		// body has had time to finish loading (kSettle, at the top of the file),
		// because the two crashes that nobody attributed both landed on a 3D
		// still in flight.

		void Vanish(const char* a_why)
		{
			g_hidePending = false;
			auto* actor = Twin();
			if (!actor || g_hidden) {
				return;
			}
			const auto from = actor->GetPosition();
			spdlog::info("[compare] vanish ({}): before - {}", a_why, Read(actor));
			if (auto* root = actor->Get3D(false)) {
				root->SetAppCulled(true);
			}
			actor->SetActivationBlocked(true);
			actor->Disable();
			g_hidden = true;
			g_hiddenAt = Clock::now();
			spdlog::info("[compare] vanish ({}): SetActivationBlocked(true) and Disable() called - right after: {} | cell {:08X}, "
						 "born in {:08X}",
				a_why, Read(actor), CellOf(actor), g_cellId);
			g_watch = true;
			g_watchAt = g_hiddenAt + kLeave;
			g_watchFrom = from;
		}

		// Called every tick while a vanish is owed. It does nothing until she has
		// a body that has been there for kSettle.
		void TryVanish()
		{
			if (!g_hidePending || Clock::now() < g_settleUntil) {
				return;
			}
			auto* actor = Twin();
			if (!actor) {
				g_hidePending = false;
				return;
			}
			if (g_cull || !actor->Get3D(false) || !actor->Is3DLoaded()) {
				return;  // the body has not arrived; the tick that culls her sets the settle time again
			}
			Vanish("the editor is closed");
		}

		// What the delete waits for, read in one place. The movement controller
		// is written and NOT waited for: a deleted figure still reads it as
		// present, and what a figure merely disabled reads is not measured.
		std::string ReadLeaving(RE::Actor* a_actor)
		{
			return fmt::format("{} | process {}, movement controller {}", Read(a_actor),
				a_actor->GetActorRuntimeData().currentProcess ? "present" : "none",
				a_actor->GetActorRuntimeData().movementController ? "present" : "none");
		}

		bool Quiet(RE::Actor* a_actor)
		{
			return a_actor->IsDisabled() && !a_actor->Get3D(false) && !a_actor->Is3DLoaded() &&
			       a_actor->GetProcessLevel() == RE::PROCESS_TYPE::kNone && !a_actor->GetActorRuntimeData().currentProcess;
		}

		// Nothing here reads or writes a figure: the module's own state goes back
		// to "there is none". What was in flight for the ones let go must not land
		// on the next - the watch that retires, the settle times, a copy being made
		// again, the swap of parts, the face load, the body still to be applied.
		void ForgetFigures()
		{
			g_made.clear();
			g_twin = {};
			g_base = nullptr;
			g_hidden = false;
			g_hiddenAt = {};
			g_hidePending = false;
			g_settleUntil = {};
			g_bodyUntil = {};
			g_watch = false;
			g_cull = false;
			g_cellId = 0;
			g_waits = false;
			g_bodySnapshot.clear();
			g_bodyPending = false;
			g_rebirth = {};
			g_previewed = false;
			g_faceBusy = false;
			g_faceReadyAt = {};
			g_partsDue = PartsDue::kNo;
			++g_figureRun;
		}

		// E36: the module forgets every figure it placed, so the next opening
		// makes a new one, and hands them to Reap. Called 3 s after the vanish
		// on the close path. Nothing is called on them here.
		void Retire(const char* a_why)
		{
			std::size_t n = 0;
			for (auto& handle : g_made) {
				auto  ptr = handle.get();
				auto* ref = ptr.get();
				if (!ref || ref->IsDeleted()) {
					continue;
				}
				// The vanish that led here is kLeave old. A figure that is not
				// disabled is not the one that vanished: Reap disables her and
				// counts from there.
				g_leaving.push_back({ handle, ref->IsDisabled() ? Clock::now() - kLeave : Clock::now(), false, false });
				++n;
			}
			spdlog::info("[compare] retire ({}): {} figure(s) let go; the next opening makes a new one", a_why, n);
			ForgetFigures();
		}

		// The editor opens again and the figure of the last opening is not gone yet.
		// She is not brought back: brought back she stands there and is not drawn.
		// She is let go as she is - disabled now when that is safe - and this opening
		// makes its own. Nothing is enabled and nothing is deleted here.
		void LetFiguresGo(bool a_busy)
		{
			if (g_made.empty()) {
				return;
			}
			const auto    now = Clock::now();
			auto*         twin = Twin();
			LetGo::Figure figure;
			figure.hidden = g_hidden;
			figure.body = twin && !g_cull && twin->Get3D(false) && twin->Is3DLoaded();
			figure.busy = a_busy || g_faceBusy || g_rebirth.pending;
			figure.settled = (std::max)(g_bodyUntil, g_faceReadyAt);
			const auto way = LetGo::Decide(figure, now);
			if (way == LetGo::Way::kNow) {
				Vanish("the editor opened again");
			}
			for (auto& handle : g_made) {
				auto  ptr = handle.get();
				auto* ref = ptr.get();
				auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
				if (!actor || actor->IsDeleted()) {
					continue;
				}
				// The decision is about the figure in use. Another one left over in
				// g_made is not disabled here.
				const auto hers = actor == twin ? way : (actor->IsDisabled() ? LetGo::Way::kAlready : LetGo::Way::kLater);
				Leaving    l;
				l.handle = handle;
				l.disableAt = LetGo::DisabledAt(hers, actor == twin ? g_hiddenAt : now, now);
				l.asked = hers != LetGo::Way::kLater;
				if (hers == LetGo::Way::kLater) {
					l.tend = true;
					l.body.since = now;
					l.body.Stir(now);
				}
				spdlog::info("[compare] let go (the menu opened): {:08X} {} - this opening makes another figure | {}",
					actor->GetFormID(),
					hers == LetGo::Way::kAlready ?
						fmt::format("was disabled {} ms ago",
							std::chrono::duration_cast<std::chrono::milliseconds>(now - l.disableAt).count()) :
					hers == LetGo::Way::kNow ? std::string("was enabled with a settled body, disabled NOW") :
											   std::string("is enabled and her body has not settled, NOT disabled here"),
					ReadLeaving(actor));
				g_leaving.push_back(l);
			}
			ForgetFigures();
		}

		// A figure let go enabled may get a body after that: each one she gets is
		// culled, with the editor open or not.
		void TendLeaving()
		{
			for (auto& l : g_leaving) {
				if (!l.tend || l.asked) {
					continue;
				}
				auto  ptr = l.handle.get();
				auto* ref = ptr.get();
				auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
				auto* root = actor && !actor->IsDeleted() && actor->Is3DLoaded() ? actor->Get3D(false) : nullptr;
				const bool fresh = l.body.Look(root, Clock::now());
				if (root && !root->GetAppCulled()) {
					root->SetAppCulled(true);
				}
				if (fresh) {
					spdlog::info("[compare] let go: {:08X} has a body, culled | {}", actor->GetFormID(), Read(actor));
				}
			}
		}

		// The only place a figure is deleted (D356), one look per tick and only
		// with the editor closed. Disable() does not act at once - right after
		// the call the figure still reads enabled, with her body - so the delete
		// waits until it is READ that she is disabled, with no body and no
		// process, and never comes in the tick of a Disable. One that never gets
		// there stays disabled and is not deleted; the save filter keeps her out
		// of every save either way.
		void Reap()
		{
			if (g_leaving.empty() || Session::MenuOpen()) {
				return;
			}
			const auto now = Clock::now();
			std::erase_if(g_leaving, [now](Leaving& l) {
				auto  ptr = l.handle.get();
				auto* ref = ptr.get();
				auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
				if (!actor || actor->IsDeleted()) {
					return true;
				}
				if (!actor->IsDisabled() && !l.asked) {
					if (l.tend && !l.body.MayDisable(now)) {
						return false;
					}
					spdlog::info("[compare] reap: {:08X} was still enabled - Disable() only, the delete waits | {}",
						actor->GetFormID(), ReadLeaving(actor));
					actor->SetActivationBlocked(true);
					actor->Disable();
					l.asked = true;
					l.disableAt = now;
					return false;
				}
				if (now - l.disableAt < kLeave) {
					return false;
				}
				if (!Quiet(actor)) {
					if (!l.waited) {
						l.waited = true;
						spdlog::info("[compare] reap: {:08X} is not deleted yet, the engine still has her | {}",
							actor->GetFormID(), ReadLeaving(actor));
					}
					return false;
				}
				const auto before = ReadLeaving(actor);
				actor->SetDelete(true);
				spdlog::info("[compare] reap: {:08X} (base {:08X}) - SetDelete(true), deleted now reads {} | before: {}",
					actor->GetFormID(), FormIdOf(actor->GetBaseObject()), actor->IsDeleted(), before);
				return true;
			});
		}

		// ----- the bridge ---------------------------------------------------------

		double Num(const nlohmann::json& a_d, const char* a_key, double a_fallback)
		{
			return a_d.is_object() && a_d.contains(a_key) && a_d[a_key].is_number()
					 ? a_d[a_key].get<double>()
					 : a_fallback;
		}



		// ----- E28: the copy is the player as she is NOW ---------------------------

		std::string HeadClasses(RE::TESNPC* a_npc)
		{
			if (!a_npc || !a_npc->headParts) {
				return "none";
			}
			std::vector<std::string> items;
			for (std::int8_t i = 0; i < a_npc->numHeadParts; ++i) {
				if (auto* part = a_npc->headParts[i]) {
					items.push_back(fmt::format("{}:{:08X}", static_cast<std::uint32_t>(part->type.get()), part->GetFormID()));
				}
			}
			std::sort(items.begin(), items.end());
			std::string out;
			for (auto& item : items) {
				out += (out.empty() ? "" : " ") + item;
			}
			return fmt::format("{} parts [{}]", items.size(), out);
		}

		// What the instrument reads: sex, race and the head part LIST of each, from
		// the base and from the actor, side by side. Logged also when they agree
		// (the positive control of the gate).
		void LogIdentity(const char* a_why)
		{
			auto* player = Player();
			auto* pbase = player ? player->GetActorBase() : nullptr;
			auto* actor = Twin();
			auto* tbase = actor ? actor->GetActorBase() : nullptr;
			if (!pbase || !tbase) {
				spdlog::info("[e28] identity ({}): no copy to read", a_why);
				return;
			}
			const auto sexOf = [](RE::TESNPC* n) { return n->GetSex() == RE::SEX::kFemale ? 1 : 0; };
			const bool same = sexOf(pbase) == sexOf(tbase) && pbase->race == tbase->race && player->GetRace() == actor->GetRace();
			spdlog::info("[e28] identity ({}): player base {:08X} sex {} race {:08X} actorRace {:08X} | copy base {:08X} (is g_base {}) "
						 "sex {} race {:08X} actorRace {:08X} | sex+race {}",
				a_why, pbase->GetFormID(), sexOf(pbase), FormIdOf(pbase->race), FormIdOf(player->GetRace()), tbase->GetFormID(),
				tbase == g_base, sexOf(tbase), FormIdOf(tbase->race), FormIdOf(actor->GetRace()), same ? "SAME" : "DIFFERENT");
			const auto pc = HeadClasses(pbase);
			const auto tc = HeadClasses(tbase);
			spdlog::info("[e28] identity ({}): head parts player {} | copy {} | {}", a_why, pc, tc, pc == tc ? "SAME" : "DIFFERENT");
		}

		// ----- what a figure reads, base and drawn (D362) ---------------------------

		std::string Rgb(const RE::Color& a_c)
		{
			return fmt::format("({},{},{})", a_c.red, a_c.green, a_c.blue);
		}

		std::string Rgb(const RE::NiColor& a_c)
		{
			return fmt::format("({:.3f},{:.3f},{:.3f})", a_c.red, a_c.green, a_c.blue);
		}

		// The head parts of the record, by name: what she is MADE of.
		std::string BaseParts(RE::TESNPC* a_npc)
		{
			std::vector<std::string> items;
			if (a_npc && a_npc->headParts) {
				for (std::int8_t i = 0; i < a_npc->numHeadParts; ++i) {
					if (auto* part = a_npc->headParts[i]) {
						items.push_back(fmt::format("{}:{}", static_cast<std::uint32_t>(part->type.get()), part->formEditorID.c_str()));
					}
				}
			}
			std::sort(items.begin(), items.end());
			std::string out;
			for (auto& item : items) {
				out += (out.empty() ? "" : " ") + item;
			}
			return out;
		}

		// Two lines per figure: the record (parts, hair colour, skin tint) and the
		// scene graph (the geometries under the face node by name, the colours of
		// their materials, the skin tint of the body, the 3D root). The second is
		// what is DRAWN, and only it can show a figure whose record changed and
		// whose head did not. Reads only.
		void LogFigure(RE::Actor* a_actor, const char* a_who, const char* a_why)
		{
			auto* npc = a_actor ? a_actor->GetActorBase() : nullptr;
			if (!npc) {
				spdlog::info("[figure] {} ({}): absent", a_who, a_why);
				return;
			}
			auto* related = npc->headRelatedData;
			auto* hair = related ? related->hairColor : nullptr;
			spdlog::info("[figure] {} ({}): base {:08X} parts [{}] | hair colour {:08X} {} | body tint {} | tint layers {}", a_who,
				a_why, npc->GetFormID(), BaseParts(npc), FormIdOf(hair), hair ? Rgb(hair->color) : std::string("-"),
				Rgb(npc->bodyTintColor), npc->tintLayers ? npc->tintLayers->size() : 0u);

			using Visit = RE::BSVisit::BSVisitControl;
			using Feature = RE::BSShaderMaterial::Feature;
			const auto materialOf = [](RE::BSGeometry* a_geometry) -> RE::BSShaderMaterial* {
				auto* property = a_geometry ? a_geometry->lightingShaderProp_cast() : nullptr;
				return property ? property->GetBaseMaterial() : nullptr;
			};

			auto*       root = a_actor->Get3D(false);
			std::string drawn;
			std::string colours;
			std::size_t count = 0;
			if (auto* face = root ? a_actor->GetFaceNodeSkinned() : nullptr) {
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geometry) {
					if (!a_geometry) {
						return Visit::kContinue;
					}
					++count;
					const char* name = a_geometry->name.c_str();
					drawn += fmt::format("{}{}{}", drawn.empty() ? "" : " ", name, a_geometry->GetAppCulled() ? "(culled)" : "");
					auto* material = materialOf(a_geometry);
					if (!material) {
						return Visit::kContinue;
					}
					if (material->GetFeature() == Feature::kHairTint) {
						colours += fmt::format(" {}=hair{}", name,
							Rgb(static_cast<RE::BSLightingShaderMaterialHairTint*>(material)->tintColor));
					} else if (material->GetFeature() == Feature::kFaceGenRGBTint) {
						colours += fmt::format(" {}=skin{}", name,
							Rgb(static_cast<RE::BSLightingShaderMaterialFacegenTint*>(material)->tintColor));
					} else if (material->GetFeature() == Feature::kFaceGen) {
						auto* tint = static_cast<RE::BSLightingShaderMaterialFacegen*>(material)->tintTexture.get();
						colours += fmt::format(" {}=facetint[{} {}]", name, static_cast<const void*>(tint), tint ? tint->name.c_str() : "");
					}
					return Visit::kContinue;
				});
			}
			std::string body;
			if (root) {
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					auto* material = materialOf(a_geometry);
					if (material && material->GetFeature() == Feature::kFaceGenRGBTint) {
						body += fmt::format(" {}{}", a_geometry->name.c_str(),
							Rgb(static_cast<RE::BSLightingShaderMaterialFacegenTint*>(material)->tintColor));
					}
					return Visit::kContinue;
				});
			}
			spdlog::info("[figure] {} ({}): drawn {} parts [{}] | colours{} | skin{} | 3D root {}{}", a_who, a_why, count, drawn,
				colours.empty() ? " none" : colours, body.empty() ? " none" : body, static_cast<const void*>(root),
				root && root->GetAppCulled() ? " (culled)" : "");
		}

		// ----- the head parts she is DRAWN with (D363) -----------------------------
		//
		// Measured: a preset load, or CopyFace, changes her record, and the hair,
		// beard, eyes, scar and brows drawn stay the ones she had - the 3D reset
		// gives the SAME root back. So what is drawn is compared with the record and
		// each part that differs is swapped with the call the panel already uses for
		// the player (Appearance). "Drawn" is read from her scene graph, by the
		// geometry names, which are the head parts' editor IDs. The face itself and
		// the mouth (misc) are not touched.
		//
		// A part that goes and has nothing to take its place is hidden: what the
		// call does with a null second part is not known, and it is never given one.
		// A part that comes where none was drawn is given a null first part, as
		// RaceMenu's own head part slider can.
		const void*              g_partsRoot = nullptr;  // the 3D the list below is about
		std::vector<std::string> g_partsHidden;          // geometries hidden here, by name

		constexpr RE::BGSHeadPart::HeadPartType kSwapTypes[] = { RE::BGSHeadPart::HeadPartType::kEyes,
			RE::BGSHeadPart::HeadPartType::kHair, RE::BGSHeadPart::HeadPartType::kFacialHair,
			RE::BGSHeadPart::HeadPartType::kScar, RE::BGSHeadPart::HeadPartType::kEyebrows };

		bool HasModel(RE::BGSHeadPart* a_part)
		{
			const char* model = a_part ? a_part->GetModel() : nullptr;
			return model && *model;
		}

		bool SwapType(RE::BGSHeadPart* a_part)
		{
			return std::find(std::begin(kSwapTypes), std::end(kSwapTypes), a_part->type.get()) != std::end(kSwapTypes);
		}

		struct DrawnPart
		{
			RE::BGSHeadPart* part = nullptr;
			RE::NiAVObject*  object = nullptr;
		};

		struct PartsRead
		{
			std::vector<DrawnPart>        drawn;   // main parts of the swap types, not hidden here
			std::vector<DrawnPart>        extras;  // extra parts of such parts (hair lines), not hidden here
			std::vector<DrawnPart>        back;    // hidden here, and the record's again
			std::vector<RE::BGSHeadPart*> wanted;  // the record's, main parts of the swap types
			std::vector<RE::BGSHeadPart*> record;  // all of the record's
			bool                          read = false;

			bool Draws(RE::BGSHeadPart* a_part) const
			{
				return std::any_of(drawn.begin(), drawn.end(), [&](const DrawnPart& d) { return d.part == a_part; });
			}
			bool Wants(RE::BGSHeadPart* a_part) const
			{
				return std::find(wanted.begin(), wanted.end(), a_part) != wanted.end();
			}
			bool WantsExtra(RE::BGSHeadPart* a_part) const
			{
				return std::any_of(record.begin(), record.end(), [&](RE::BGSHeadPart* r) {
					return r == a_part || std::find(r->extraParts.begin(), r->extraParts.end(), a_part) != r->extraParts.end();
				});
			}
		};

		bool HiddenHere(RE::NiAVObject* a_object)
		{
			return a_object->GetAppCulled() &&
			       std::find(g_partsHidden.begin(), g_partsHidden.end(), a_object->name.c_str()) != g_partsHidden.end();
		}

		PartsRead ReadParts(RE::Actor* a_actor)
		{
			PartsRead out;
			auto*     npc = a_actor ? a_actor->GetActorBase() : nullptr;
			auto*     root = a_actor ? a_actor->Get3D(false) : nullptr;
			auto*     face = root ? a_actor->GetFaceNodeSkinned() : nullptr;
			auto*     data = RE::TESDataHandler::GetSingleton();
			if (!npc || !face || !data) {
				return out;
			}
			out.read = true;
			if (g_partsRoot != root) {
				g_partsRoot = root;
				g_partsHidden.clear();
			}
			std::vector<RE::NiAVObject*> shapes;
			RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geometry) {
				if (a_geometry && !a_geometry->name.empty()) {
					shapes.push_back(a_geometry);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			for (std::int8_t i = 0; npc->headParts && i < npc->numHeadParts; ++i) {
				auto* part = npc->headParts[i];
				if (!part) {
					continue;
				}
				out.record.push_back(part);
				if (!part->IsExtraPart() && SwapType(part)) {
					out.wanted.push_back(part);
				}
			}
			// The extra parts that go and come with a hair, a beard and so on. Others (a
			// mouth the face brings) are none of this module's business.
			auto&                                       parts = data->GetFormArray<RE::BGSHeadPart>();
			std::unordered_set<const RE::BGSHeadPart*> owned;
			for (auto* part : parts) {
				if (part && !part->IsExtraPart() && SwapType(part)) {
					owned.insert(part->extraParts.begin(), part->extraParts.end());
				}
			}
			for (auto* part : parts) {
				if (!part || part->formEditorID.empty()) {
					continue;
				}
				const bool extra = part->IsExtraPart();
				if (extra ? !owned.contains(part) : !SwapType(part)) {
					continue;
				}
				for (auto* shape : shapes) {
					// Both are the game's interned strings: one name, one pointer.
					if (shape->name != part->formEditorID) {
						continue;
					}
					if (HiddenHere(shape)) {
						if (extra ? out.WantsExtra(part) : out.Wants(part)) {
							out.back.push_back({ part, shape });
						}
						continue;
					}
					(extra ? out.extras : out.drawn).push_back({ part, shape });
				}
			}
			return out;
		}

		// What of her record is not drawn (-), or is drawn and not of her record (+).
		std::string PartsOff(RE::Actor* a_actor)
		{
			const auto  read = ReadParts(a_actor);
			std::string out;
			const auto  add = [&out](const char* a_sign, RE::BGSHeadPart* a_part) {
				out += fmt::format("{}{}{}", out.empty() ? "" : " ", a_sign, a_part->formEditorID.c_str());
			};
			if (!read.read) {
				return "no head";
			}
			for (auto* part : read.wanted) {
				if (HasModel(part) && !read.Draws(part)) {
					add("-", part);
				}
			}
			for (const auto& d : read.drawn) {
				if (!read.Wants(d.part)) {
					add("+", d.part);
				}
			}
			for (const auto& d : read.extras) {
				if (!read.WantsExtra(d.part)) {
					add("+", d.part);
				}
			}
			return out;
		}

		void HidePart(const DrawnPart& a_drawn, const char* a_why)
		{
			a_drawn.object->SetAppCulled(true);
			g_partsHidden.emplace_back(a_drawn.object->name.c_str());
			spdlog::info("[compare] parts ({}): '{}' hidden, nothing takes its place", a_why, a_drawn.object->name.c_str());
		}

		// Swaps on HER what differs; never on the player, and only with her own base.
		void SwapParts(const char* a_why)
		{
			BodyStirs();
			auto* actor = Twin();
			auto* player = Player();
			if (!actor || !player || actor == player || !actor->GetActorBase() ||
				actor->GetActorBase() == player->GetActorBase()) {
				spdlog::warn("[compare] parts ({}): the copy is not distinct from the character - nothing done", a_why);
				return;
			}
			auto read = ReadParts(actor);
			if (!read.read) {
				spdlog::info("[compare] parts ({}): she has no head - nothing done", a_why);
				return;
			}
			if (!read.back.empty()) {
				// Hidden here before and the record's again: shown, not swapped in twice.
				for (const auto& d : read.back) {
					d.object->SetAppCulled(false);
					spdlog::info("[compare] parts ({}): '{}' shown again", a_why, d.object->name.c_str());
					std::erase(g_partsHidden, std::string(d.object->name.c_str()));
				}
				read = ReadParts(actor);
			}
			int swaps = 0;
			for (const auto type : kSwapTypes) {
				std::vector<DrawnPart>        gone;
				std::vector<RE::BGSHeadPart*> come;
				RE::BGSHeadPart*              bare = nullptr;  // the record's "none" of this type: a part with no model
				for (const auto& d : read.drawn) {
					if (d.part->type.get() == type && !read.Wants(d.part)) {
						gone.push_back(d);
					}
				}
				for (auto* part : read.wanted) {
					if (part->type.get() != type) {
						continue;
					}
					if (!HasModel(part)) {
						bare = part;
					} else if (!read.Draws(part)) {
						come.push_back(part);
					}
				}
				for (std::size_t i = 0; i < (std::max)(gone.size(), come.size()); ++i) {
					auto* old = i < gone.size() ? gone[i].part : nullptr;
					auto* now = i < come.size() ? come[i] : bare;
					if (!now) {
						HidePart(gone[i], a_why);
						continue;
					}
					spdlog::info("[compare] parts ({}): type {} Actor::ChangeHeadPart({:08X}, {} -> {}) ...", a_why,
						static_cast<std::uint32_t>(type), actor->GetFormID(), old ? old->formEditorID.c_str() : "nothing",
						now->formEditorID.c_str());
					Appearance::ActorChangeHeadPart(actor, old, now);
					++swaps;
				}
			}
			spdlog::info("[compare] parts ({}): {} swapped", a_why, swaps);
		}

		// What the swaps left behind: the hair line of the hair that went. Only where
		// the part that should be there IS drawn - an old part is better than a hole.
		void HideStrayParts(const char* a_why)
		{
			const auto read = ReadParts(Twin());
			for (const auto& part : read.wanted) {
				if (HasModel(part) && !read.Draws(part)) {
					return;
				}
			}
			for (const auto* list : { &read.drawn, &read.extras }) {
				for (const auto& d : *list) {
					if (!(d.part->IsExtraPart() ? read.WantsExtra(d.part) : read.Wants(d.part))) {
						HidePart(d, a_why);
					}
				}
			}
		}

		// After an update: the copy made again wears the player's record and is drawn
		// with what she had. Waits for the face load of the switch-on, whose 3D may
		// bring the parts by itself; then swaps, and looks again when they had time.
		void TryParts()
		{
			if (g_partsDue == PartsDue::kNo || !g_on || g_rebirth.pending || g_faceBusy) {
				return;
			}
			const auto now = Clock::now();
			auto*      actor = Twin();
			if (now < g_partsAt || now < g_faceReadyAt || !actor || !actor->Get3D(false) || !actor->Is3DLoaded()) {
				return;
			}
			if (g_partsDue == PartsDue::kSwap) {
				LogFigure(actor, "the second figure", "update, before the parts");
				SwapParts("update");
				g_partsDue = PartsDue::kLook;
				g_partsAt = now + kSettle;
				return;
			}
			g_partsDue = PartsDue::kNo;
			HideStrayParts("update");
			RefreshLook(actor, "update, the parts");
			LogFigure(actor, "the second figure", "update, after the parts");
			const auto off = PartsOff(actor);
			spdlog::info("[compare] parts (update): {}", off.empty() ? "drawn = record" : "still off: " + off);
		}

		// The figures of the copy standing in the player's room, a LIST: every
		// reference whose base is one this module made.
		void CountFigures(const char* a_why)
		{
			auto* player = Player();
			auto* cell = player ? player->GetParentCell() : nullptr;
			if (!cell) {
				spdlog::info("[e28] figures ({}): no cell", a_why);
				return;
			}
			std::string list;
			int         n = 0;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
				auto* b = actor ? actor->GetActorBase() : nullptr;
				if (b && std::find(g_bases.begin(), g_bases.end(), b) != g_bases.end()) {
					++n;
					list += fmt::format(" [{:08X} base {:08X} {} 3D {}{}]", actor->GetFormID(), b->GetFormID(),
						actor->IsDisabled() ? "disabled" : "ENABLED", actor->Is3DLoaded() ? "loaded" : "none",
						actor == Twin() ? " CURRENT" : "");
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			spdlog::info("[e28] figures ({}): {} in cell {:08X}:{}", a_why, n, CellOf(player), list.empty() ? " none" : list);
		}

		bool Stale()
		{
			if (g_previewed) {
				return true;
			}
			auto* player = Player();
			auto* actor = Twin();
			auto* pbase = player ? player->GetActorBase() : nullptr;
			auto* tbase = actor ? actor->GetActorBase() : nullptr;
			if (!pbase || !tbase) {
				return false;
			}
			return pbase->GetSex() != tbase->GetSex() || pbase->race != tbase->race || player->GetRace() != actor->GetRace();
		}

		// What turning the comparison on does to a body that is already there.
		void Present(const char* a_why)
		{
			Dress(a_why, true);
			Show();
			ApplyBody(a_why);
			RefreshLook(Twin(), a_why);
			FaceByPreset(a_why);
		}

		// Route A: the SAME reference, which draws; its base is made the player's
		// (sex, race, head parts, face) and its 3D is rebuilt. No new reference,
		// so nothing is left in the world.
		bool StartResync(const char* a_why, double a_left, double a_right, bool a_wasOn)
		{
			spdlog::info("[e28] resync ({}): start", a_why);
			LogIdentity("resync, before");
			CountFigures("resync, before");
			auto* player = Player();
			auto* actor = Twin();
			auto* pbase = player ? player->GetActorBase() : nullptr;
			if (!actor || !pbase || !g_base) {
				g_why = "there is no copy to update";
				return false;
			}
			const bool pf = pbase->GetSex() == RE::SEX::kFemale;
			g_base->SetActorBaseFlag(RE::ACTOR_BASE_DATA::Flag::kFemale, pf, false);
			g_base->race = pbase->race;
			spdlog::info("[e28] resync: base {:08X} sex now reads {}, race {:08X}", g_base->GetFormID(),
				g_base->GetSex() == RE::SEX::kFemale ? 1 : 0, FormIdOf(g_base->race));
			CopyFace(pbase, g_base);
			// CopyFace adds and replaces; it cannot take away. A part the copy holds
			// and the player does not (a beard the player no longer has) is dropped
			// by closing the gap in the copy's OWN array (its pointer is distinct
			// from the player's: logged by CopyFace).
			if (g_base->headParts && g_base->headParts != pbase->headParts) {
				std::int8_t kept = 0;
				for (std::int8_t i = 0; i < g_base->numHeadParts; ++i) {
					auto*      part = g_base->headParts[i];
					bool       playerHas = false;
					for (std::int8_t j = 0; j < pbase->numHeadParts; ++j) {
						playerHas = playerHas || pbase->headParts[j] == part;
					}
					if (playerHas) {
						g_base->headParts[kept++] = part;
					} else {
						spdlog::info("[e28] resync: head part '{}' ({:08X}, class {}) is not the player's - dropped", FormLabel(part),
							FormIdOf(part), part ? static_cast<std::uint32_t>(part->type.get()) : 99u);
					}
				}
				g_base->numHeadParts = kept;
			}
			if (g_previewed) {
				// The preset's body went onto her reference; the player's goes back.
				CopyBody(actor);
				g_previewed = false;
			}
			auto* root = actor->Get3D(false);
			g_rebirth.oldRoot = root;
			if (root) {
				root->SetAppCulled(true);
			}
			spdlog::info("[e28] resync: DoReset3D(true) on {:08X} (root {})", actor->GetFormID(), static_cast<const void*>(root));
			actor->DoReset3D(true);
			g_rebirth.pending = true;
			g_rebirth.inPlace = true;
			g_rebirth.wasOn = a_wasOn;
			g_rebirth.left = a_left;
			g_rebirth.right = a_right;
			g_rebirth.why = a_why;
			g_rebirth.deadline = Clock::now() + std::chrono::milliseconds(8000);
			g_settleUntil = Clock::now() + kSettle;
			BodyStirs();
			return true;
		}

		// Called every tick while a rebirth is owed.
		void TryFinishRebirth()
		{
			if (!g_rebirth.pending) {
				return;
			}
			auto* actor = Twin();
			if (Clock::now() >= g_rebirth.deadline) {
				g_rebirth.pending = false;
				g_why = "the new copy's body did not arrive";
				spdlog::warn("[e28] rebirth: the new body did not arrive in 8 s");
				Panel::Stage::FramePair(false, g_rebirth.left, g_rebirth.right);
				g_on = false;
				Push("rebirth failed");
				return;
			}
			if (!actor || g_cull || !actor->Get3D(false) || !actor->Is3DLoaded()) {
				return;
			}
			if (g_rebirth.inPlace && static_cast<const void*>(actor->Get3D(false)) == g_rebirth.oldRoot &&
				Clock::now() < g_rebirth.deadline - std::chrono::milliseconds(5000)) {
				return;  // the 3D is still the old one
			}
			// E28: the pair is measured on her head, and a head read the instant her body
			// arrived put her at the edge of the screen (boot E28a). She settles first.
			if (Clock::now() < g_settleUntil) {
				return;
			}
			g_rebirth.pending = false;
			g_why.clear();
			if (g_rebirth.inPlace) {
				auto* now = actor->Get3D(false);
				spdlog::info("[e28] resync: 3D root {} -> {} ({})", g_rebirth.oldRoot, static_cast<const void*>(now),
					static_cast<const void*>(now) == g_rebirth.oldRoot ? "the SAME node" : "a new node");
				if (now) {
					now->SetAppCulled(true);
				}
			}
			if (!Place()) {
				Panel::Stage::FramePair(false, g_rebirth.left, g_rebirth.right);
				g_on = false;
				Push("rebirth refused");
				return;
			}
			Present("the copy was made again");
			g_partsDue = PartsDue::kSwap;
			g_partsAt = Clock::now() + kSettle;
			Panel::Stage::FramePair(true, g_rebirth.left, g_rebirth.right);
			g_on = true;
			LogIdentity("update, after");
			CountFigures("update, after");
			Push("update done");
		}

		// ----- a named preset on the twin (1.7 E10, D362) --------------------------
		//
		// "See it before": the .jslot the page names, from the presets folder, is
		// loaded onto the twin and not onto the player. The route is the one the
		// switch-on already uses for the face (FaceLoadStart): CharGen.
		// LoadCharacterPresetEx with the twin as the actor, and under the same
		// gate - it writes the twin's TESNPC, so it is dispatched only when that
		// base is provably not the player's. The player is never an argument of
		// anything here. A refusal is a line in the log and a reply to the page,
		// and the twin is left as she was.
		//
		// The load is only the first half. It writes her record, and a record is
		// not a drawing: once her 3D has settled, the head parts that differ are
		// swapped (SwapParts), and the reply leaves only after that. Nothing of the
		// player's face goes near her on this path - no CopyFace, no FaceByPreset,
		// no Present.
		//
		//   kWaiting     the copy is still being made (the switch-on's own face load
		//                goes through the Papyrus queue and would land ON the preview)
		//   kLoading     LoadCharacterPresetEx is out
		//   kRebuilding  her 3D settles, then her head parts are swapped
		struct PreviewRun
		{
			enum class Stage
			{
				kNone,
				kWaiting,
				kLoading,
				kRebuilding
			};

			Stage             stage = Stage::kNone;
			std::uint32_t     token = 0;  // a callback of an earlier run carries another one
			std::string       name;
			bool              answered = false;  // the page was already told how it ended
			Clock::time_point deadline{};
			Clock::time_point settle{};
			const void*       rootBefore = nullptr;  // before the load
			const void*       rootOld = nullptr;     // when the load returned
			bool              swapped = false;       // SwapParts ran
			Clock::time_point swapUntil{};           // how long its parts may take to be drawn
			const void*       playerRoot = nullptr;
			std::string       playerBefore;
		} g_preview;

		constexpr auto kPreviewReady = std::chrono::milliseconds(10000);
		constexpr auto kPreviewLoad = std::chrono::milliseconds(15000);
		constexpr auto kPreviewBody = std::chrono::milliseconds(8000);
		constexpr auto kPreviewParts = std::chrono::milliseconds(2000);

		// RaceMenu writes tint masks only for the player: on a figure the preset's
		// skin tone reaches the body and not the face. Said with every preview.
		constexpr auto kFaceToneNote = "The body shows the preset's skin tone, the face does not: Apply shows both.";

		// Her own hair colour form. LoadCharacterPresetEx WRITES the colour into the
		// form it is given, and RaceMenu's one mutable form is the one the player's
		// hair points at.
		RE::BGSColorForm* g_previewHair = nullptr;

		RE::BGSColorForm* PreviewHair()
		{
			if (!g_previewHair) {
				auto* source = Core::RaceMenuSync::HairColorForm();
				auto* copy = source ? source->CreateDuplicateForm(true, nullptr) : nullptr;
				g_previewHair = copy && copy != source ? copy->As<RE::BGSColorForm>() : nullptr;
				spdlog::info("[compare] preview: hair colour form of her own {:08X} (made from {:08X})", FormIdOf(g_previewHair),
					FormIdOf(source));
			}
			return g_previewHair;
		}

		bool Previewing() { return g_preview.stage != PreviewRun::Stage::kNone; }
		bool PreviewRebuilding() { return g_preview.stage == PreviewRun::Stage::kRebuilding; }

		// What of the player a preview must leave alone, in one string.
		std::string PlayerRead()
		{
			auto* npc = Player() ? Player()->GetActorBase() : nullptr;
			auto* hair = npc && npc->headRelatedData ? npc->headRelatedData->hairColor : nullptr;
			auto* shared = Core::RaceMenuSync::HairColorForm();
			return fmt::format("parts [{}] hair {:08X} {} (RaceMenu's form {}) tint {} stamp {:016x}", BaseParts(npc), FormIdOf(hair),
				hair ? Rgb(hair->color) : std::string("-"), shared ? Rgb(shared->color) : std::string("-"),
				npc ? Rgb(npc->bodyTintColor) : std::string("-"), FaceStamp(npc));
		}

		void PreviewReply(const std::string& a_name, bool a_ok, const std::string& a_why, const std::string& a_note = {})
		{
			Panel::Bridge::Send("compare-previewed", { { "name", a_name }, { "ok", a_ok }, { "why", a_why }, { "note", a_note } },
				true);
		}

		// The end of a run. The page gets one answer per run.
		void PreviewEnd(bool a_ok, const std::string& a_why, const std::string& a_note = {})
		{
			spdlog::info("[compare] preview \"{}\": {}{}{}{}{}", g_preview.name, a_ok ? "done" : "not shown", a_ok ? "" : " - ", a_why,
				a_note.empty() ? "" : " | note: ", a_note);
			if (!g_preview.answered) {
				PreviewReply(g_preview.name, a_ok, a_why, a_note);
			}
			const auto token = g_preview.token;
			g_preview = {};
			g_preview.token = token + 1;
		}

		// RaceMenu writes tint masks only for the player. For her it writes the skin
		// tint of the body, so the skin tone layer of her record is given that same
		// colour: without it the record holds the head of one person and the body of
		// another. Her own record only.
		void SkinToneFollows(RE::TESNPC* a_mine, RE::TESNPC* a_hers)
		{
			if (!a_hers || !a_hers->tintLayers || (a_mine && a_mine->tintLayers == a_hers->tintLayers)) {
				spdlog::info("[compare] preview: skin tone layer NOT written ({})",
					a_hers && a_hers->tintLayers ? "the list is the player's" : "she has no layers");
				return;
			}
			const auto sex = static_cast<std::uint32_t>(a_hers->GetSex());
			auto*      face = a_hers->race && sex < RE::SEXES::kTotal ? a_hers->race->faceRelatedData[sex] : nullptr;
			if (!face || !face->tintMasks) {
				return;
			}
			for (std::uint32_t i = 0; i < a_hers->tintLayers->size(); ++i) {
				auto* layer = (*a_hers->tintLayers)[i];
				if (!layer || (a_mine && a_mine->tintLayers && i < a_mine->tintLayers->size() && (*a_mine->tintLayers)[i] == layer)) {
					continue;
				}
				for (const auto* asset : *face->tintMasks) {
					if (asset && asset->texture.index == layer->tintIndex &&
						static_cast<std::uint32_t>(asset->texture.skinTone.get()) == static_cast<std::uint32_t>(RE::TintMask::Type::kSkinTone)) {
						const auto was = layer->tintColor;
						layer->tintColor.red = a_hers->bodyTintColor.red;
						layer->tintColor.green = a_hers->bodyTintColor.green;
						layer->tintColor.blue = a_hers->bodyTintColor.blue;
						spdlog::info("[compare] preview: skin tone layer {} {} -> {}", layer->tintIndex, Rgb(was), Rgb(layer->tintColor));
						break;
					}
				}
			}
		}

		void PreviewLoaded(const std::string& a_name, std::uint32_t a_token, std::uint32_t a_run, bool a_value)
		{
			if (g_preview.stage != PreviewRun::Stage::kLoading || g_preview.token != a_token) {
				spdlog::warn("[compare] preview \"{}\": LoadCharacterPresetEx returned {} for a run that is over", a_name, a_value);
				if (a_run == g_figureRun) {
					g_settleUntil = (std::max)(g_settleUntil, Clock::now() + kSettle);
					BodyStirs();
				} else {
					LeavingStir();
				}
				return;
			}
			spdlog::info("[compare] preview \"{}\": LoadCharacterPresetEx on the second figure returned {}", a_name, a_value);
			if (!a_value) {
				return PreviewEnd(false, "RaceMenu could not load this preset");
			}
			auto* actor = Twin();
			auto* npc = actor ? actor->GetActorBase() : nullptr;
			if (!npc) {
				return PreviewEnd(false, "the copy is gone");
			}
			auto* root = actor->Get3D(false);
			g_preview.rootOld = root;
			if (root) {
				root->SetAppCulled(true);
			}
			if (g_on) {
				LogFigure(actor, "the second figure", "preview, the load returned");
				SkinToneFollows(Player() ? Player()->GetActorBase() : nullptr, npc);
				spdlog::info("[compare] preview: the parts of {:08X} are swapped once her 3D settles (root before the load {}, now {})",
					actor->GetFormID(), g_preview.rootBefore, static_cast<const void*>(root));
			} else {
				// Compare went off, or the editor closed, while RaceMenu worked. RaceMenu's
				// own call asks for a new 3D, so the run still waits for it - to keep it
				// culled - and does nothing more.
				spdlog::info("[compare] preview: Compare is off - she is only kept culled");
			}
			g_preview.stage = PreviewRun::Stage::kRebuilding;
			g_preview.deadline = Clock::now() + kPreviewBody;
			g_preview.settle = Clock::now() + kSettle;
			g_settleUntil = (std::max)(g_settleUntil, g_preview.settle);
			BodyStirs();
		}

		class PreviewDone : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			PreviewDone(std::string a_name, std::uint32_t a_token, std::uint32_t a_run) :
				_name(std::move(a_name)), _token(a_token), _run(a_run)
			{}

			void operator()(RE::BSScript::Variable a_result) override
			{
				const bool value = a_result.IsBool() && a_result.GetBool();
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([name = _name, token = _token, run = _run, value]() { PreviewLoaded(name, token, run, value); });
				}
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::string   _name;
			std::uint32_t _token;
			std::uint32_t _run;
		};

		// A file name of the presets folder and nothing else: no separator, no
		// drive, no way up.
		bool PlainPresetName(const std::string& a_name)
		{
			if (a_name.empty() || a_name.size() > 128 || a_name == Preset::Library::kPreviewName) {
				return false;
			}
			if (a_name.find_first_of("\\/:*?\"<>|") != std::string::npos || a_name.find("..") != std::string::npos) {
				return false;
			}
			return a_name.front() != ' ' && a_name.back() != ' ' && a_name.back() != '.';
		}

		void PreviewLoad()
		{
			auto* player = Player();
			auto* actor = Twin();
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* mine = player ? player->GetActorBase() : nullptr;
			auto* hers = actor ? actor->GetActorBase() : nullptr;
			if (!vm || !mine || !hers) {
				return PreviewEnd(false, "the game is not ready");
			}
			// What the load writes must not be the player's: the record, and the two
			// blocks of it the load writes through a pointer.
			if (mine == hers || mine->GetFormID() == hers->GetFormID() || (mine->headParts && mine->headParts == hers->headParts) ||
				(mine->headRelatedData && mine->headRelatedData == hers->headRelatedData)) {
				return PreviewEnd(false, "the copy is not distinct from the character");
			}
			auto* hair = PreviewHair();
			g_preview.playerRoot = player->Get3D(false);
			g_preview.playerBefore = PlayerRead();
			g_preview.rootBefore = actor->Get3D(false);
			LogFigure(actor, "the second figure", "preview, before");
			LogFigure(player, "the player", "preview, before");
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new PreviewDone(g_preview.name, g_preview.token, g_figureRun));
			auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(actor), std::string(g_preview.name),
				static_cast<RE::BGSColorForm*>(hair), std::int32_t(-1));
			g_preview.stage = PreviewRun::Stage::kLoading;
			g_preview.deadline = Clock::now() + kPreviewLoad;
			const bool sent = vm->DispatchStaticCall("CharGen", "LoadCharacterPresetEx", args, callback);
			spdlog::info("[compare] preview \"{}\": CharGen.LoadCharacterPresetEx(figure {:08X}, hair {:08X}, -1) dispatched: {}",
				g_preview.name, actor->GetFormID(), FormIdOf(hair), sent);
			if (!sent) {
				return PreviewEnd(false, "the load was refused");
			}
			g_previewed = true;
		}

		// Her 3D is ready: she is put where she was (Place keeps the turn and the
		// shift), dressed as the player is, and shown. The camera is not asked
		// anything: it is the same pair.
		void PreviewShow()
		{
			auto* actor = Twin();
			auto* now = actor->Get3D(false);
			spdlog::info("[compare] preview: 3D root {} -> {} -> {} ({})", g_preview.rootBefore, g_preview.rootOld,
				static_cast<const void*>(now), static_cast<const void*>(now) == g_preview.rootOld ? "the SAME node" : "a new node");
			now->SetAppCulled(true);
			if (!g_on) {
				return PreviewEnd(false, "Compare was turned off");
			}
			if (!Place()) {
				const auto why = g_why;
				g_on = false;
				Panel::Stage::FramePair(false, 0.0, 1.0);
				Push("preview, not placed");
				return PreviewEnd(false, why);
			}
			Dress("a preset was previewed", true);
			Show();
			HideStrayParts("preview");
			RefreshLook(actor, "a preset was previewed");
			const auto off = PartsOff(actor);
			spdlog::info("[compare] parts (preview): {}", off.empty() ? "drawn = record" : "still off: " + off);
			LogFigure(actor, "the second figure", "preview, shown");
			LogFigure(Player(), "the player", "preview, shown");
			const auto  after = PlayerRead();
			const void* root = Player() ? Player()->Get3D(false) : nullptr;
			spdlog::info("[compare] preview: the player {} | 3D root {} -> {} ({})",
				after == g_preview.playerBefore ? "reads the SAME" : "reads DIFFERENT: " + g_preview.playerBefore + " -> " + after,
				g_preview.playerRoot, root, root == g_preview.playerRoot ? "the same node" : "ANOTHER node");
			PreviewEnd(true, "",
				off.empty() ? std::string(kFaceToneNote) : std::string(kFaceToneNote) + " Not every head part could be redrawn.");
		}

		// Called every tick while a preview is in flight.
		void TryPreview()
		{
			if (!Previewing()) {
				return;
			}
			const auto now = Clock::now();
			auto*      actor = Twin();
			const bool body = actor && actor->Get3D(false) && actor->Is3DLoaded();
			switch (g_preview.stage) {
			case PreviewRun::Stage::kWaiting:
				if (!g_on || !actor) {
					return PreviewEnd(false, "Compare was turned off");
				}
				if (body && !g_cull && !g_rebirth.pending && !g_faceBusy && now >= g_faceReadyAt &&
					g_partsDue == PartsDue::kNo) {
					return PreviewLoad();
				}
				if (now >= g_preview.deadline) {
					return PreviewEnd(false, "the copy is still being made");
				}
				return;
			case PreviewRun::Stage::kLoading:
				if (now >= g_preview.deadline) {
					return PreviewEnd(false, "RaceMenu did not answer");
				}
				return;
			case PreviewRun::Stage::kRebuilding:
				if (!actor) {
					return PreviewEnd(false, "the copy is gone");
				}
				if (!g_on) {
					// Off in the middle of it: whatever body she has at each instant is
					// not drawn. The run goes on until the new one is there.
					if (auto* root = actor->Get3D(false)) {
						root->SetAppCulled(true);
					}
				}
				if (now >= g_preview.deadline) {
					if (g_on) {
						g_on = false;
						g_why = "the new copy's body did not arrive";
						Panel::Stage::FramePair(false, 0.0, 1.0);
						Push("preview failed");
					}
					return PreviewEnd(false, "the new copy's body did not arrive");
				}
				if (!body || now < g_preview.settle) {
					return;
				}
				if (g_on && !g_preview.swapped) {
					g_preview.swapped = true;
					g_preview.swapUntil = now + kPreviewParts;
					SwapParts("preview");
					return;
				}
				if (g_on && now < g_preview.swapUntil && !PartsOff(actor).empty()) {
					return;  // the new parts may come on a later tick
				}
				return PreviewShow();
			default:
				return;
			}
		}

		void OnComparePreview(const nlohmann::json& a_data)
		{
			const auto name = a_data.is_object() && a_data.contains("name") && a_data["name"].is_string() ?
			                      a_data["name"].get<std::string>() :
			                      std::string();
			const auto refuse = [&name](const char* a_why) {
				spdlog::info("[compare] preview \"{}\" refused: {} - the second figure is as she was", name, a_why);
				PreviewReply(name, false, a_why);
			};
			if (!PlainPresetName(name)) {
				return refuse("no valid preset name");
			}
			if (Previewing()) {
				return refuse("a preview is still running");
			}
			std::error_code ec;
			const auto      u8 = std::u8string(name.begin(), name.end());
			const auto      path = Preset::Library::Folder() / std::filesystem::path(u8 + std::u8string(u8".jslot"));
			if (!std::filesystem::is_regular_file(path, ec)) {
				return refuse("the preset file is not in the presets folder");
			}
			if (!Session::MenuOpen() || !g_on || !Twin()) {
				return refuse("turn Compare on first");
			}
			g_preview.name = name;
			g_preview.stage = PreviewRun::Stage::kWaiting;
			g_preview.deadline = Clock::now() + kPreviewReady;
			spdlog::info("[compare] preview \"{}\": asked{}", name,
				g_faceBusy || g_rebirth.pending ? " - it waits for the copy to be made" : "");
			TryPreview();
		}

		void OnCompareUpdate(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen() || !g_on) {
				spdlog::warn("[e28] compare-update with the editor closed or the comparison off - ignored");
				Push("compare-update ignored");
				return;
			}
			if (Previewing()) {
				g_why = "a preview is still running";
				Push("compare-update refused, not now");
				return;
			}
			double left = 0.0;
			double right = 1.0;
			if (a_data.is_object() && a_data.contains("frame") && a_data["frame"].is_object()) {
				left = Num(a_data["frame"], "left", 0.0);
				right = Num(a_data["frame"], "right", 1.0);
			}
			g_why.clear();
			if (!StartResync("the page asked for an update", left, right, true)) {
				Panel::Stage::FramePair(false, left, right);
				g_on = false;
				Push("compare-update refused");
			}
		}

		void OnCompareGet(const nlohmann::json&) { Push("the page asked"); }

#ifdef LIFECAST_TUNING
		// Development build only (E20.2): the dress and the refresh WITH the comparison
		// already on and her body on screen, so a frame can sit on each side of it.
		// E24.1: the graph read, on demand, for both figures. Read-only.
		void OnCompareGraph(const nlohmann::json&)
		{
			DumpGraph(Twin(), "the second figure (asked)");
			DumpGraph(RE::PlayerCharacter::GetSingleton(), "the player (asked)");
		}

		void OnCompareDress(const nlohmann::json&)
		{
			if (!g_on) {
				spdlog::warn("[compare] compare-dress while the comparison is off - ignored");
				return;
			}
			Dress("asked by the page (development build)", true);
		}
#endif

		// Turns her by a DELTA, in degrees, from where she stands now: SetAngle
		// with the player's heading plus everything turned so far, then the
		// same Update3DPosition(true) Place() ends on, and nothing else - no
		// MoveTo, so she does not leave her spot. Measured (E4, 13 sequences):
		// this holds for 10 s, and only Place() undoes it; Place() now adds
		// g_turn, so the update and the switch-on give the turn back.
		void OnCompareTurn(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen() || !g_on) {
				spdlog::warn("[compare] compare-turn with the comparison off or the editor closed - ignored");
				return;
			}
			if (!a_data.is_object() || !a_data.contains("deg") || !a_data["deg"].is_number()) {
				spdlog::warn("[compare] compare-turn without a number \"deg\" - ignored");
				return;
			}
			const double asked = a_data["deg"].get<double>();
			if (!std::isfinite(asked) || std::fabs(asked) > 180.0) {
				spdlog::warn("[compare] compare-turn of {} deg is not a finite step inside 180 - ignored", asked);
				return;
			}
			if (g_rebirth.pending || PreviewRebuilding()) {
				spdlog::warn("[compare] compare-turn while a new copy is being made - ignored");
				return;
			}
			auto* player = Player();
			auto* ref = TwinRef();
			if (!player || !ref || !TwinHere() || !ref->Is3DLoaded()) {
				spdlog::warn("[compare] compare-turn: there is no second figure with a body in this room - ignored");
				return;
			}

			constexpr double kPi = 3.14159265358979323846;
			const auto       t0 = Clock::now();
			g_turn = static_cast<float>(std::remainder(static_cast<double>(g_turn) + asked * kPi / 180.0, 2.0 * kPi));
			auto heading = player->GetAngle();
			heading.z += g_turn;
			ref->SetAngle(heading);
			ref->Update3DPosition(true);
			const double took = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
			spdlog::info("[compare] turn: asked {:+.1f} deg, kept {:+.1f} deg, she reads z={:.4f} (player z={:.4f}), took {:.3f} ms",
				asked, static_cast<double>(g_turn) * 180.0 / kPi, ref->GetAngle().z, player->GetAngle().z, took);
		}

		// Moves her by a DELTA, in world units, on the two axes Stage keeps the
		// shift in (screen right, and away from the camera). The total is cut to
		// Stage's limits, and she goes to PairSpot - which now includes it - by
		// SetPosition and the same Update3DPosition(true) Place() ends on. No
		// MoveTo: she stays in this cell (moving within the cell with the menu
		// open keeps her drawn, boot 80) and keeps her turn. The camera is not
		// moved; the next framing solve aims at where she is.
		void OnCompareMove(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen() || !g_on) {
				spdlog::warn("[compare] compare-move with the comparison off or the editor closed - ignored");
				return;
			}
			if (!a_data.is_object()) {
				spdlog::warn("[compare] compare-move without an object - ignored");
				return;
			}
			double asked[2] = { 0.0, 0.0 };
			bool   any = false;
			int    i = 0;
			for (const char* key : { "across", "depth" }) {
				if (a_data.contains(key)) {
					if (!a_data[key].is_number() || !std::isfinite(a_data[key].get<double>())) {
						spdlog::warn("[compare] compare-move: \"{}\" is not a finite number - ignored", key);
						return;
					}
					asked[i] = a_data[key].get<double>();
					any = true;
				}
				++i;
			}
			if (!any) {
				spdlog::warn("[compare] compare-move without \"across\" or \"depth\" - ignored");
				return;
			}
			if (g_rebirth.pending || PreviewRebuilding()) {
				spdlog::warn("[compare] compare-move while a new copy is being made - ignored");
				return;
			}
			auto* player = Player();
			auto* ref = TwinRef();
			if (!player || !ref || !TwinHere() || !ref->Is3DLoaded()) {
				spdlog::warn("[compare] compare-move: there is no second figure with a body in this room - ignored");
				return;
			}

			const auto t0 = Clock::now();
			const auto before = Panel::Stage::PairShiftNow();
			bool       cut = false;
			const auto kept = Panel::Stage::ShiftPair(asked[0], asked[1], cut);
			RE::NiPoint3 spot;
			if (!Panel::Stage::PairSpot(spot)) {
				spdlog::warn("[compare] compare-move: Stage has no kept frame - the shift is kept, she is not moved");
				return;
			}
			ref->SetPosition(spot);
			ref->Update3DPosition(true);
			const double took = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
			double       readAcross = 0.0;
			double       readDepth = 0.0;
			Panel::Stage::PairReads(ref->GetPosition(), readAcross, readDepth);
			spdlog::info("[compare] move: asked across {:+.1f} depth {:+.1f}, kept across {:+.1f} depth {:+.1f}{}, she "
						 "reads {} - {:.1f} across and {:+.1f} deep from the player, took {:.3f} ms",
				asked[0], asked[1], kept.across, kept.depth,
				cut ? fmt::format(" (CUT: the sum was across {:+.1f} depth {:+.1f})", before.across + asked[0],
						  before.depth + asked[1]) :
					  std::string(),
				P(ref->GetPosition()), readAcross, readDepth, took);
		}

		void OnCompareSet(const nlohmann::json& a_data)
		{
			if (!Session::MenuOpen()) {
				spdlog::warn("[compare] compare-set with the RaceSex Menu closed - ignored");
				return;
			}
			if (!a_data.is_object() || !a_data.contains("on") || !a_data["on"].is_boolean()) {
				spdlog::warn("[compare] compare-set without a boolean \"on\" - ignored");
				return;
			}
			const bool wantOn = a_data["on"].get<bool>();
			if (wantOn && !g_available) {
				g_why = g_availableWhy;
				spdlog::warn("[compare] compare-set on refused: not available this opening - {}", g_availableWhy);
				Push("compare-set refused, not available");
				return;
			}

			// The character view's own edges, which only the page knows: the
			// panel covers the left of the screen, so the middle of the window
			// is not the middle of what the player can see. Missing, the rule
			// frames against the whole window and says so.
			double left = 0.0;
			double right = 1.0;
			if (a_data.contains("frame") && a_data["frame"].is_object()) {
				left = Num(a_data["frame"], "left", 0.0);
				right = Num(a_data["frame"], "right", 1.0);
			} else {
				spdlog::warn("[compare] compare-set with no \"frame\" - the rule will centre the pair on the whole "
							 "window, panel included");
			}

			g_why.clear();
			if (wantOn == g_on) {
				Push("compare-set, already there");
				return;
			}

			if (wantOn && Previewing()) {
				g_why = "a preview is still running";
				Push("compare-set refused, not now");
				return;
			}
			if (wantOn && Stale()) {
				// E28: the copy was made for another sex or race than the player has
				// now. A copy is the player as she is, so it is made again.
				if (!StartResync("the comparison was turned on and the copy was stale", left, right, false)) {
					Push("compare-set refused");
				}
				return;
			}
			if (wantOn) {
				// Every failure below leaves the panel whole: g_why says what
				// happened, g_on stays false, and nothing else in the panel
				// depends on this module.
				if (!Place()) {
					Push("compare-set refused");
					return;
				}
				// Before the uncull, so she is never seen in her own default
				// outfit: identical at the instant of repointing (D106). Every
				// switch-on, not once per figure: "the instant of repointing" is
				// THIS instant, and boot 93 ran it once and skipped it on the
				// second switch-on of the same opening, which would leave her in
				// last switch-on's clothes if the player changed in between.
				bool dressHer = true;
#ifdef LIFECAST_TUNING
				// Development build only, like Panel/Stage's "stage-tune": a frame of
				// her BEFORE the dress (E20.2). A release build has no such field.
				if (a_data.contains("dress") && a_data["dress"].is_boolean()) {
					dressHer = a_data["dress"].get<bool>();
				}
				if (!dressHer) {
					spdlog::info("[compare] compare-set: dress SKIPPED on request (development build) - she is seen in "
								 "her own outfit until \"compare-dress\" arrives");
				}
#endif
				if (dressHer) {
					Dress("the comparison was turned on", true);
				}
				if (!Show()) {
					Push("compare-set refused");
					return;
				}
				// E21.2: boot 111 applied the morphs on the tick her body arrived,
				// while she was still culled, and she was not drawn afterwards. The
				// apply moves here, to the moment she is shown.
				ApplyBody("the comparison was turned on");
				RefreshLook(Twin(), "the comparison was turned on");
#ifdef LIFECAST_TUNING
				PresetRoute("the comparison was turned on");
				RefreshLook(Twin(), "after the preset route");
#endif
				// The face: the RaceMenu's own preset route, onto the copy. A crash with
				// SMP inside CharGen.LoadCharacterPresetEx on a copy is what the SMP-NPC
				// crash fix covers; it is advice, not a requirement (D241). The FSMP may
				// open a message box; the Switcher lets the panel go of the focus while
				// it is there.
				FaceByPreset("the comparison was turned on");
					Panel::Stage::FramePair(true, left, right);
				g_on = true;
				LogIdentity("the comparison was turned on");
				CountFigures("the comparison was turned on");
			} else {
				Park("the comparison was turned off");
				Wait("the comparison was turned off");
				Panel::Stage::FramePair(false, left, right);
				g_on = false;
			}
			Push("after compare-set");
		}

		// ----- the session --------------------------------------------------------

		// Where the twin is BORN: in OnOpened, with the menu already open - this
		// tick never gives birth. Born there she draws when the console is NOT
		// open at that moment; born with the console open she gets no render
		// passes and is never drawn (D267), and brought back from an earlier
		// opening she is not drawn either, so she never is (LetFiguresGo). The switcher closes the console before the
		// editor opens when showracemenu is typed into it (D268), so that birth
		// is the console-closed one; g_available stays as the net for any other
		// way in.
		//
		// What this tick does is bring her body in, watch it, and retire her
		// after a vanish. When none of that is pending it costs a few bool reads.
		void OnTick()
		{
			if (g_cull) {
				auto* actor = Twin();
				if (actor && actor->Get3D(false)) {
					const auto flash =
						std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_bornAt).count();
					// Placed with no 3D: nothing of her existed to draw during the gap, so
					// it is how long she existed WITHOUT a body, not how long she showed.
					spdlog::info("[compare] the body arrived {} ms after she was placed - she had no 3D until then, "
								 "so nothing of her was drawn during the gap",
						flash);
					spdlog::info("[compare] the body arrived - {}", Read(actor));
					Park("the body finally loaded");
					g_settleUntil = Clock::now() + kSettle;
					g_bodyUntil = g_settleUntil;
				}
			}

			if (g_watch && Clock::now() >= g_watchAt) {
				g_watch = false;
				if (auto* actor = Twin()) {
					spdlog::info("[compare] watch, 3 s later: {} | moved {:.2f} units from where she was", Read(actor),
						actor->GetPosition().GetDistance(g_watchFrom));
				}
				// The watch after a vanish is the moment she has been disabled for
				// 3 s with her body gone: she is retired here, never in the tick
				// of the Disable.
				if (g_hidden && !Session::MenuOpen()) {
					Retire("the editor is closed");
				}
			}
			WatchWait();
			TendLeaving();
			Reap();
			TryVanish();
			TryFinishRebirth();
			TryParts();
			TryPreview();
		}

		void OnOpened()
		{
			g_on = false;
			// Before anything of her state is reset: what is in flight for her is
			// what says whether she may be disabled now.
			LetFiguresGo(Previewing());
			if (Previewing()) {
				PreviewEnd(false, "the editor was closed");
			}
			g_faceBusy = false;
			g_turn = 0.0f;
			g_wait = {};
			Panel::Stage::ClearPairShift();
			g_why.clear();
			// Read first, before anything this opening does: the console can still
			// be open here when the editor was opened from it by any way other
			// than the showracemenu command (the switcher closes the console
			// before that one opens the editor, and only queues its close
			// otherwise).
			auto*      ui = RE::UI::GetSingleton();
			const bool consoleOpen = ui && ui->IsMenuOpen(RE::Console::MENU_NAME);
			bool       bornNow = false;
			// The log line says which birth this is: with the menu already open.
			spdlog::warn("[compare] menu opened with no second figure in this room - one is made NOW, with the "
						 "menu already OPEN - a birth path this module has never measured");
			bornNow = Make("born with the menu already open");

			// The figure draws only when she was born in THIS opening with the
			// console not open. Born with it open she is present but not drawn, so
			// the button is not offered.
			g_available = bornNow && !consoleOpen;
			if (g_available) {
				g_availableWhy = "born in this opening with the console not open";
			} else if (consoleOpen) {
				g_availableWhy = "the console was open at birth and the figure does not draw";
			} else {
				g_availableWhy = "no figure could be made";
			}
			spdlog::info("[compare] availability: {} - {} (console {}, figure {})",
				g_available ? "AVAILABLE" : "NOT AVAILABLE, the button is not shown", g_availableWhy,
				consoleOpen ? "OPEN" : "closed", bornNow ? "born now" : "not made");

			// Pushed rather than only reset: the page does not reliably ask
			// again across a Finish and reopen, which is the defect found
			// in Undress.
			Push("menu opened");
		}

		void OnClosed()
		{
			if (g_on) {
				Park("the RaceSex Menu closed");
				Wait("the RaceSex Menu closed");
			}
			if (g_turn != 0.0f) {
				spdlog::info("[compare] turn: kept 0.0 deg (the editor closed; it was {:+.1f} deg)",
					static_cast<double>(g_turn) * 180.0 / 3.14159265358979323846);
			}
			g_turn = 0.0f;
			if (const auto shift = Panel::Stage::PairShiftNow(); shift.across != 0.0 || shift.depth != 0.0) {
				spdlog::info("[compare] move: kept across +0.0 depth +0.0 (the editor closed; it was across {:+.1f} depth "
							 "{:+.1f})",
					shift.across, shift.depth);
			}
			Panel::Stage::ClearPairShift();
			// Culled is not gone: until the Disable below she can still be
			// talked to in the world (E36). Not from now on.
			if (auto* actor = Twin()) {
				actor->SetActivationBlocked(true);
			}
			g_on = false;
			g_why.clear();
			// A preview in flight: the page is told now. With RaceMenu's load out or
			// her 3D being remade the run goes on, only to keep the new body culled
			// until she vanishes (TryPreview).
			if (g_preview.stage == PreviewRun::Stage::kWaiting) {
				PreviewEnd(false, "the editor was closed");
			} else if (Previewing()) {
				g_preview.answered = true;
				PreviewReply(g_preview.name, false, "the editor was closed");
			}
			// E19: she goes when the editor does. TryVanish waits for her body,
			// and the watch 3 s after the Disable retires her (E36).
			g_hidePending = true;
			g_settleUntil = Clock::now() + kSettle;
		}

		// The save asks every form whether it is to be written; for a reference
		// this module placed the answer is no, whatever state she is in, and
		// in whatever game of this process she was placed (D248).
		struct KeepOutOfSave
		{
			static bool thunk(RE::TESObjectREFR* a_this, RE::BGSSaveFormBuffer* a_buf)
			{
				if (a_this) {
					const auto  id = a_this->GetFormID();
					const auto* base = a_this->GetObjectReference();  // the pointer only
					bool        ours = false;
					{
						std::scoped_lock lock(g_keepOutLock);
						ours = g_keepOut.contains(id) && g_keepOutBases.contains(base);
					}
					if (ours) {
						spdlog::info("[compare] save: {:08X} is a figure this module placed (by id and base) - kept out of the save",
							id);
						return false;
					}
				}
				return func(a_this, a_buf);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		LIFECAST_VR_BEFORE("save hook install (Character vtable slot 0x0D)");
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_Character[0] };
		KeepOutOfSave::func = vtbl.write_vfunc(0x0D, KeepOutOfSave::thunk);
		spdlog::info("[compare] save filter on Character::CheckSaveGame (0x0D) installed");
		Session::OnMenuOpened(&OnOpened);
		Session::OnMenuClosed(&OnClosed);
		Session::OnTick(&OnTick);
		Panel::Bridge::On("compare-get", &OnCompareGet);
		Panel::Bridge::On("compare-set", &OnCompareSet);
		Panel::Bridge::On("compare-update", &OnCompareUpdate);
		Panel::Bridge::On("compare-turn", &OnCompareTurn);
		Panel::Bridge::On("compare-move", &OnCompareMove);
		Panel::Bridge::On("compare-preview", &OnComparePreview);
#ifdef LIFECAST_TUNING
		Panel::Bridge::On("compare-dress", &OnCompareDress);
		Panel::Bridge::On("compare-graph", &OnCompareGraph);
		Panel::Bridge::On("e32-f50", [](const nlohmann::json& a_data) {
			g_saveDelayMs = a_data.value("delay", 0);
			g_guardOff = !a_data.value("guard", true);
			spdlog::warn("[face-preset] development build: the next Save is held {} ms, guard {}", g_saveDelayMs.load(),
				g_guardOff.load() ? "OFF" : "ON");
		});
#endif
		g_installed = true;
		spdlog::info("[compare] installed");
	}

	void BeforeSave()
	{
		// Nothing is called on her. A save can come while she stands with her
		// body loaded (a game that saves as the editor closes), and deleting her
		// there is the state D356 removes. What keeps her out is KeepOutOfSave.
		const auto log = [](const RE::ObjectRefHandle& a_handle, const char* a_what) {
			auto  ptr = a_handle.get();
			auto* ref = ptr.get();
			auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
			if (actor && !actor->IsDeleted()) {
				spdlog::info("[compare] save: {:08X} ({}) is left as she is, the filter keeps her out | {}", actor->GetFormID(),
					a_what, ReadLeaving(actor));
			}
		};
		for (auto& handle : g_made) {
			log(handle, "in use or going");
		}
		for (auto& l : g_leaving) {
			log(l.handle, "let go");
		}
	}

	void GameChanged()
	{
		// The references of the game being left are that game's, and the
		// handles to them are about to mean nothing. Nothing is called on them.
		// The save filter does NOT forget them: a retired figure can outlive
		// the load, still in memory, and the next save would write her (D248).
		// An ID handed out again goes with another base, which the filter
		// lets through.
		++g_figureRun;
		g_made.clear();
		g_leaving.clear();
		g_twin = {};
		g_base = nullptr;
		g_hidden = false;
		g_hidePending = false;
		g_watch = false;
		g_cull = false;
		g_cellId = 0;
		g_waits = false;
		g_on = false;
		{
			// A callback of the game being left must not find its run.
			const auto token = g_preview.token;
			g_preview = {};
			g_preview.token = token + 1;
		}
		g_previewHair = nullptr;
		g_previewed = false;
		g_faceBusy = false;
		g_partsDue = PartsDue::kNo;
		g_turn = 0.0f;
		Panel::Stage::ClearPairShift();
	}

	bool IsFigure(const RE::TESObjectREFR* a_ref)
	{
		const auto is = [&](const RE::ObjectRefHandle& a_handle) { return a_ref && a_handle.get().get() == a_ref; };
		return is(g_twin) || std::any_of(g_made.begin(), g_made.end(), is) ||
		       std::any_of(g_leaving.begin(), g_leaving.end(), [&](const Leaving& a_l) { return is(a_l.handle); });
	}

	void MirrorWorn()
	{
		if (!g_on) {
			return;
		}
		Dress("the player's clothes changed under us");
	}
}
