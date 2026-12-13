// NpcSave.cpp
// Lifecast

#include "Edit/NpcSave.h"
#include "Edit/Npc.h"
#include "Edit/NpcBody.h"
#include "Edit/NpcBodyData.h"
#include "Edit/NpcFace.h"
#include "Edit/NpcHead.h"
#include "Edit/NpcPartsBack.h"
#include "Edit/NpcPutBack.h"
#include "Edit/NpcSaveData.h"
#include "Edit/NpcShapeBack.h"
#include "Edit/Session.h"

#include "Core/ActorSkin.h"
#include "Core/SkeeLink.h"

#include <atomic>
#include <fstream>
#include <mutex>
#include <set>

namespace Lifecast::Edit::NpcSave
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		namespace Data = NpcSaveData;

		constexpr std::uint32_t kRecord = 'NPCE';

		// A head built again is painted once two reads this far apart are
		// equal, and not before kSettleMin; kSettleMax paints what is there.
		constexpr auto kSettleMin = std::chrono::milliseconds(30);
		constexpr auto kSettleGap = std::chrono::milliseconds(15);
		constexpr auto kSettleMax = std::chrono::milliseconds(3000);
		// The head without its shape is waited for less: it is on the screen.
		constexpr auto kPlainMax = std::chrono::milliseconds(1000);

		// D452: the per-frame work goes on while a game loads and while this puts
		// an edit on. What follows is behind this gate: a load, a save and a
		// session wait for it (Hold), the per-frame work goes away and comes back
		// the next frame.
		NpcPutBack::Gate g_gate;
		constexpr auto   kHoldMax = std::chrono::milliseconds(3000);

		// Frames of the last load, the ones of them that came while the edits were
		// put back and went away, and the thread they were on: for the log.
		std::atomic<std::uint32_t> g_framesLoading{ 0 };
		std::atomic<std::uint32_t> g_framesOff{ 0 };
		std::atomic<std::uint32_t> g_frameThread{ 0 };

		// Whether a character's 3D loading is worth a task: there is an edit.
		std::atomic<bool> g_watch{ false };

		// From a load's start to its end the edits are the ones of the game that
		// is going: nothing is put on or painted (AfterLoad does).
		bool g_loading = false;

		// 3D that loaded while somebody was in: looked at on the next frame.
		std::mutex              g_lateLock;
		std::vector<RE::FormID> g_late;

		std::uint32_t Thread() { return static_cast<std::uint32_t>(REX::W32::GetCurrentThreadId()); }

		// Each base as it was before its first edit or put-back in this run.
		std::unordered_map<const RE::TESNPC*, NpcSnapshot> g_pristine;
		std::unordered_map<const RE::TESNPC*, RE::FormID>  g_refs;
		// Each such base's id, read while it was alive: a base made in memory
		// is gone after a load, and its pointer must not be read then.
		std::unordered_map<const RE::TESNPC*, RE::FormID>  g_ids;
		// What the loaded save had, by base (ids resolved).
		std::map<RE::FormID, Data::Npc> g_saved;
		// Bases of the save whose character was not there to load the preset on.
		std::set<RE::FormID> g_waiting;
		// Read from the co-save, put back at kPostLoadGame.
		std::vector<Data::Npc> g_loaded;
		std::uint32_t          g_readDropped = 0;

		struct Job
		{
			RE::ActorHandle   actor;
			RE::FormID        base{ 0 };
			std::string       why;
			Clock::time_point at{};
			bool              needChange{ false };  // the head being built is not the one read before
			NpcKeep::Head     old;
			NpcKeep::Head     last;
			Clock::time_point lastAt{};
			// D447: the head being built is the one without the sculpt; once read,
			// this preset goes on.
			std::string       then;
			// D451: pieces of the parts RaceMenu refused, put back and drawn once
			// more: the head is not the one to read before it has them.
			std::vector<std::string> needs;
		};
		std::vector<Job> g_jobs;

		// The head of a base built from its preset without the sculpt: what the
		// shape that came back is measured against. Empty when it was not read.
		struct PlainHead
		{
			std::size_t   key{ 0 };  // the preset and the values it was built from
			NpcKeep::Head head;
		};
		std::map<RE::FormID, PlainHead> g_plain;

		// Bases whose preset in RaceMenu is from before the load and could not be
		// let go of then.
		std::set<RE::FormID> g_stale;

		// Since the load: bases whose preset with the shape RaceMenu took, and
		// the ones that had to be put on once more.
		std::set<RE::FormID> g_shapeOn;
		std::set<RE::FormID> g_again;

		void Leave()
		{
			g_watch = !g_saved.empty() || !g_pristine.empty();
			g_gate.Leave();
		}

		// After TryEnter.
		struct Out
		{
			Out() = default;
			~Out() { Leave(); }
			Out(const Out&) = delete;
			Out& operator=(const Out&) = delete;
		};

		struct Hold
		{
			explicit Hold(const char* a_who)
			{
				if (!g_gate.Enter(kHoldMax)) {
					spdlog::warn("[npc-save] {}: the work of another thread did not end in {} ms - it goes on without it (thread {})", a_who,
						kHoldMax.count(), Thread());
				}
			}
			~Hold() { Leave(); }
			Hold(const Hold&) = delete;
			Hold& operator=(const Hold&) = delete;
		};

		double Ms(Clock::duration a_d) { return std::chrono::duration<double, std::milli>(a_d).count(); }

		std::string NameOf(RE::TESObjectREFR* a_ref)
		{
			const char* n = a_ref ? a_ref->GetDisplayFullName() : nullptr;
			return n ? n : "";
		}

		std::uint32_t Pack(const RE::Color& a_c)
		{
			return static_cast<std::uint32_t>(a_c.red) | (static_cast<std::uint32_t>(a_c.green) << 8) |
			       (static_cast<std::uint32_t>(a_c.blue) << 16) | (static_cast<std::uint32_t>(a_c.alpha) << 24);
		}

		RE::Color Unpack(std::uint32_t a_v)
		{
			RE::Color c;
			c.red = static_cast<std::uint8_t>(a_v & 0xFF);
			c.green = static_cast<std::uint8_t>((a_v >> 8) & 0xFF);
			c.blue = static_cast<std::uint8_t>((a_v >> 16) & 0xFF);
			c.alpha = static_cast<std::uint8_t>((a_v >> 24) & 0xFF);
			return c;
		}

		// A form a save can name: one of a plugin, never one made in memory.
		std::uint32_t Savable(const RE::TESForm* a_form)
		{
			return a_form && !a_form->IsDynamicForm() ? a_form->GetFormID() : 0u;
		}

		// The base's values now, into the record.
		void TakeValues(RE::TESNPC* a_base, Data::Npc& a_n)
		{
			const auto s = NpcSnapshot::Capture(a_base);
			a_n.base = a_base->GetFormID();
			a_n.hasFace = s.hasFace;
			for (std::size_t i = 0; i < Data::kMorphs; ++i) {
				a_n.morphs[i] = s.morphs[i];
			}
			for (std::size_t i = 0; i < Data::kParts; ++i) {
				a_n.parts[i] = s.parts[i];
			}
			a_n.heads.clear();
			for (const auto* p : s.heads) {
				if (const auto id = Savable(p)) {
					a_n.heads.push_back(id);
				}
			}
			a_n.weight = s.weight;
			a_n.height = s.height;
			a_n.hasHrd = s.hasHrd;
			a_n.ownHair = s.hairColor && NpcFace::IsOwnHairColor(a_base, s.hairColor);
			a_n.hairColor = a_n.ownHair ? 0u : Savable(s.hairColor);
			a_n.hairRgb = s.hairColor ? Pack(s.hairColor->color) : 0u;
			a_n.faceDetails = Savable(NpcFace::Complexion(a_base));
			a_n.bodyTint = Pack(s.bodyTint);
		}

		// The record's values as a copy of the base: what is not in the save
		// (a free hair colour) is made again.
		NpcSnapshot ValuesOf(RE::TESNPC* a_base, const Data::Npc& a_n)
		{
			auto s = NpcSnapshot::Capture(a_base);
			s.have = true;
			s.hasFace = a_n.hasFace;
			for (std::size_t i = 0; i < Data::kMorphs; ++i) {
				s.morphs[i] = a_n.morphs[i];
			}
			for (std::size_t i = 0; i < Data::kParts; ++i) {
				s.parts[i] = a_n.parts[i];
			}
			s.heads.clear();
			for (const auto id : a_n.heads) {
				if (auto* p = RE::TESForm::LookupByID<RE::BGSHeadPart>(id)) {
					s.heads.push_back(p);
				}
			}
			s.weight = a_n.weight;
			s.height = a_n.height;
			s.hasHrd = a_n.hasHrd;
			if (a_n.ownHair) {
				s.hairColor = NpcFace::OwnHairColor(a_base);
				if (s.hairColor) {
					s.hairColor->color = Unpack(a_n.hairRgb);
				}
			} else {
				s.hairColor = a_n.hairColor ? RE::TESForm::LookupByID<RE::BGSColorForm>(a_n.hairColor) : nullptr;
			}
			s.faceDetails = a_n.faceDetails ? RE::TESForm::LookupByID<RE::BGSTextureSet>(a_n.faceDetails) : nullptr;
			s.bodyTint = Unpack(a_n.bodyTint);
			return s;
		}

		// ---- the head painted once built ------------------------------------------

		Job MakeJob(RE::Actor* a_actor, RE::FormID a_base, const std::string& a_why, bool a_needChange)
		{
			Job j;
			j.actor = a_actor->GetHandle();
			j.base = a_base;
			j.why = a_why;
			j.needChange = a_needChange;
			if (a_needChange) {
				j.old = NpcHead::Read(a_actor);
			}
			return j;
		}

		// In place of the ones the base had. The waits count from here.
		void AddJob(Job a_job)
		{
			std::erase_if(g_jobs, [&](const Job& a_j) { return a_j.base == a_job.base; });
			a_job.at = Clock::now();
			g_jobs.push_back(std::move(a_job));
		}

		// The head as it is, painted again.
		void QueuePaint(RE::Actor* a_actor, RE::FormID a_base, const char* a_why)
		{
			// A job that waits for the preset's rebuild stays: painting before it
			// would be lost when the head is built again.
			if (std::any_of(g_jobs.begin(), g_jobs.end(), [&](const Job& a_j) { return a_j.base == a_base && a_j.needChange; })) {
				return;
			}
			AddJob(MakeJob(a_actor, a_base, a_why, false));
		}

		std::size_t PlainKey(const Data::Npc& a_n)
		{
			std::string text = a_n.preset;
			const auto  add = [&](const void* a_at, std::size_t a_size) { text.append(static_cast<const char*>(a_at), a_size); };
			add(a_n.heads.data(), a_n.heads.size() * sizeof(a_n.heads[0]));
			add(a_n.morphs.data(), a_n.morphs.size() * sizeof(a_n.morphs[0]));
			add(a_n.parts.data(), a_n.parts.size() * sizeof(a_n.parts[0]));
			add(&a_n.weight, sizeof(a_n.weight));
			return std::hash<std::string>{}(text);
		}

		// The plain head kept for this edit, or null when it was never tried.
		const PlainHead* PlainOf(const Data::Npc& a_n)
		{
			const auto it = g_plain.find(a_n.base);
			return it != g_plain.end() && it->second.key == PlainKey(a_n) ? &it->second : nullptr;
		}

		bool HasSculpt(const Data::Npc& a_n)
		{
			const auto shape = NpcBodyData::ShapeOf(a_n.preset);
			return shape.sculpt && shape.sculpt->find('{') != std::string::npos;
		}

		// D447: one line per character put back, with the shape its preset asks
		// for and the one its head has. RaceMenu says yes to a preset and may
		// draw the head without it.
		NpcPutBack::Seen MeasureShape(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_why, const NpcKeep::Head& a_now)
		{
			const auto it = g_saved.find(a_base->GetFormID());
			if (it == g_saved.end() || NpcFace::Has(a_base)) {
				return NpcPutBack::Seen::kNoneToExpect;  // the session's own rebuilds are measured there
			}
			const auto  id = a_base->GetFormID();
			const auto  name = NameOf(a_actor);
			const auto& n = it->second;
			if (!HasSculpt(n)) {
				spdlog::info("[npc-save] shape {:08X} \"{}\" ({}): none to expect - the saved preset has no shape of its own", id, name, a_why);
				return NpcPutBack::Seen::kNoneToExpect;
			}
			const auto* plain = PlainOf(n);
			const auto  r = plain ? NpcShapeBack::Measure(NpcShapeBack::HostsOf(n.preset), NpcFace::PieceHosts(a_base), plain->head, a_now) :
			                        NpcShapeBack::Result{};
			if (!r.Measured()) {
				spdlog::warn("[npc-save] shape {:08X} \"{}\" ({}): NOT MEASURED - {}", id, name, a_why,
					!plain || plain->head.empty() ? std::string("the head without the shape could not be read") : NpcShapeBack::Describe(r));
				return NpcPutBack::Seen::kNotMeasured;
			}
			const auto text = std::format("[npc-save] shape {:08X} \"{}\" ({}): {} - {}", id, name, a_why, NpcShapeBack::Describe(r),
				r.Back() ? "shape back" : "shape MISSING");
			if (r.Back()) {
				spdlog::info("{}", text);
			} else {
				spdlog::warn("{}", text);
			}
			return r.Back() ? NpcPutBack::Seen::kBack : NpcPutBack::Seen::kMissing;
		}

		// D452: whether the edit has to go on once more. A head without the shape
		// the save has is never left with no line of its own.
		bool PutAgain(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_why, const NpcKeep::Head& a_now)
		{
			const auto id = a_base->GetFormID();
			const auto it = g_saved.find(id);
			if (it == g_saved.end() || NpcFace::Has(a_base)) {
				return false;
			}
			const auto  seen = !a_now.empty()         ? MeasureShape(a_actor, a_base, a_why, a_now) :
			                   HasSculpt(it->second) ? NpcPutBack::Seen::kNotMeasured :
			                                           NpcPutBack::Seen::kNoneToExpect;
			const auto* plain = PlainOf(it->second);
			const bool  put = g_shapeOn.contains(id);
			// With no head at all there is nothing a second plain one would tell.
			switch (NpcPutBack::After(seen, put, a_now.empty() || (plain && !plain->head.empty()), g_again.contains(id))) {
			case NpcPutBack::Next::kAgain:
				g_again.insert(id);
				if (plain && plain->head.empty()) {
					g_plain.erase(id);
				}
				spdlog::warn("[npc-save] shape {:08X} \"{}\" ({}): {} - the edit goes on once more", id, NameOf(a_actor), a_why,
					!put                                  ? "the preset with it was not put on" :
					seen == NpcPutBack::Seen::kMissing ? "the head does not have it" :
														 "there was no head without it to compare with");
				return true;
			case NpcPutBack::Next::kLost:
				spdlog::warn("[npc-save] shape {:08X} \"{}\" ({}): LOST - put on again, and the head still does not have the shape the save has", id,
					NameOf(a_actor), a_why);
				return false;
			case NpcPutBack::Next::kUnknown:
				spdlog::warn("[npc-save] shape {:08X} \"{}\" ({}): UNKNOWN - the preset with it was put on, and the head could not be compared", id,
					NameOf(a_actor), a_why);
				return false;
			default:
				return false;
			}
		}

		// D451: one line per character put back, with the pieces her base's parts
		// draw and the ones the head has.
		void MeasureParts(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_why, const NpcKeep::Head& a_now)
		{
			if (!g_saved.contains(a_base->GetFormID()) || NpcFace::Has(a_base)) {
				return;
			}
			const auto r = NpcPartsBack::Compare(NpcFace::PieceNames(NpcSnapshot::Capture(a_base).heads), a_now);
			const auto text = std::format("[npc-save] parts {:08X} \"{}\" ({}): {}", a_base->GetFormID(), NameOf(a_actor), a_why,
				NpcPartsBack::Describe(r));
			if (r.Back()) {
				spdlog::info("{}", text);
			} else {
				spdlog::warn("{}", text);
			}
		}

		// What the head is painted with: the edit finished in this run, else
		// the save's.
		bool PlanOf(RE::TESNPC* a_base, std::vector<Data::Paint>& a_plan)
		{
			if (NpcFace::Has(a_base)) {
				Data::Npc n;
				if (!NpcFace::Persisted(a_base, n)) {
					return false;  // an edit not finished: the session paints it
				}
				a_plan = std::move(n.paint);
				return true;
			}
			const auto it = g_saved.find(a_base->GetFormID());
			if (it == g_saved.end()) {
				return false;
			}
			a_plan = it->second.paint;
			return true;
		}

		void PutShape(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_preset, const std::string& a_why);
		void Put(RE::Actor* a_actor, RE::TESNPC* a_base, const Data::Npc& a_n, const char* a_why, bool a_measure);
		void OnLoaded(RE::FormID a_id);

		// The head without the shape is there, or will not be: it is kept to
		// measure against, and the whole preset goes on.
		void EndPlain(RE::Actor* a_actor, RE::TESNPC* a_base, Job a_job, NpcKeep::Head a_head)
		{
			const auto it = g_saved.find(a_job.base);
			if (it == g_saved.end()) {
				return;
			}
			g_plain[a_job.base] = { PlainKey(it->second), std::move(a_head) };
			PutShape(a_actor, a_base, a_job.then, a_job.why);
		}

		void Work()
		{
			if (g_loading) {
				g_frameThread = Thread();
				++g_framesLoading;
				return;
			}
			std::vector<RE::FormID> late;
			{
				std::scoped_lock lock(g_lateLock);
				late.swap(g_late);
			}
			for (const auto id : late) {
				OnLoaded(id);
			}
			if (g_jobs.empty()) {
				return;
			}
			// A session paints its own head; a head still without its shape is not
			// left waiting for a session over somebody else to end.
			const bool active = Npc::Active();
			const auto now = Clock::now();
			struct Ended
			{
				Job           job;
				NpcKeep::Head head;
			};
			std::vector<Ended> ended;  // put on after the walk: it adds jobs
			struct Again
			{
				RE::NiPointer<RE::Actor> actor;
				RE::TESNPC*              base;
				std::string              why;
			};
			std::vector<Again> again;  // the same
			for (auto it = g_jobs.begin(); it != g_jobs.end();) {
				auto& j = *it;
				if ((active && j.then.empty()) || now - j.at < kSettleMin || now - j.lastAt < kSettleGap) {
					++it;
					continue;
				}
				auto  actor = j.actor.get();
				auto* base = actor ? actor->GetActorBase() : nullptr;
				if (!actor || !base || base->GetFormID() != j.base || !actor->Is3DLoaded()) {
					spdlog::info("[npc-save] paint of {:08X} ({}) dropped: the character or its 3D is gone", j.base, j.why);
					if (!j.then.empty()) {
						ended.push_back({ std::move(j), {} });
					}
					it = g_jobs.erase(it);
					continue;
				}
				if (NpcFace::Working(base)) {
					++it;
					continue;
				}
				auto       head = NpcHead::Read(actor.get());
				const bool late = now - j.at > (j.then.empty() ? kSettleMax : kPlainMax);
				const bool ready = !head.empty() && (!j.needChange || !NpcHead::Same(head, j.old)) && NpcHead::Same(head, j.last);
				if (!late && !(ready && NpcPartsBack::Shows(head, j.needs))) {
					j.last = std::move(head);
					j.lastAt = now;
					++it;
					continue;
				}
				if (!j.then.empty()) {
					if (!ready) {
						spdlog::warn("[npc-save] {:08X}: the head without the shape did not settle in {} ms - the shape is put on unmeasured", j.base,
							kPlainMax.count());
						head.clear();
					} else {
						spdlog::info("[npc-save] {:08X}: the head without the shape was read {:.0f} ms after, on thread {} - the shape goes on", j.base,
							Ms(now - j.at), Thread());
					}
					ended.push_back({ std::move(j), std::move(head) });
					it = g_jobs.erase(it);
					continue;
				}
				std::vector<Data::Paint> plan;
				if (!PlanOf(base, plan)) {
					spdlog::info("[npc-save] paint of {:08X} ({}): no saved paint any more", j.base, j.why);
					it = g_jobs.erase(it);
					continue;
				}
				int        named = 0;
				const int  painted = head.empty() ? 0 : NpcFace::PaintPlan(actor.get(), plan, head, named);
				spdlog::info("[npc-save] repaint {:08X} \"{}\" ({}): head read {:.0f} ms after{}, {} pieces in the head, {} named by "
							 "the save ({} entries), {} painted",
					j.base, NameOf(actor.get()), j.why, Ms(now - j.at),
					ready ? "" : (head.empty() ? " - NO HEAD within the wait" : " - it did not settle within the wait"), head.size(), named,
					plan.size(), painted);
				const auto why = j.why;
				it = g_jobs.erase(it);
				if (PutAgain(actor.get(), base, why, head)) {
					again.push_back({ actor, base, why });
				}
				MeasureParts(actor.get(), base, why, head);
			}
			for (auto& e : ended) {
				auto  actor = e.job.actor.get();
				auto* base = actor ? actor->GetActorBase() : nullptr;
				if (base && base->GetFormID() == e.job.base) {
					const bool read = !e.head.empty();
					EndPlain(actor.get(), base, std::move(e.job), std::move(e.head));
					if (!read && !actor->Is3DLoaded()) {
						g_plain.erase(base->GetFormID());  // tried again when its 3D is back
					}
				} else if (g_saved.contains(e.job.base)) {
					g_waiting.insert(e.job.base);
					spdlog::info("[npc-save] {:08X}: its character went away before the shape was on - put back when it loads", e.job.base);
				}
			}
			for (const auto& a : again) {
				if (const auto it = g_saved.find(a.base->GetFormID()); it != g_saved.end()) {
					const auto n = it->second;
					Put(a.actor.get(), a.base, n, a.why.c_str(), true);
				}
			}
		}

		// Every frame. Somebody in is on another thread, or further up this one:
		// what they are at is not to be seen yet.
		void Tick()
		{
			if (!g_gate.TryEnter()) {
				g_frameThread = Thread();
				++g_framesOff;
				return;
			}
			const Out out;
			Work();
		}

		// ---- putting the edit on again ------------------------------------------------

		std::string PresetName(RE::FormID a_base) { return std::format("LifecastNpc_{:08X}", a_base); }

		std::string PresetFile(RE::FormID a_base)
		{
			return std::format("Data\\SKSE\\Plugins\\CharGen\\Exported\\{}.jslot", PresetName(a_base));
		}

		struct Loaded
		{
			bool   written{ false };
			bool   loaded{ false };
			double ms{ 0.0 };
		};

		// The preset goes to the file RaceMenu reads it from, as the editor
		// writes it (NpcFace Load), and is loaded on the character: RaceMenu
		// maps the base to it, in place of the one it had.
		Loaded LoadText(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_text)
		{
			Loaded            out;
			const std::string file = PresetFile(a_base->GetFormID());
			const std::string load = std::format("SKSE\\Plugins\\CharGen\\Exported\\{}.jslot", PresetName(a_base->GetFormID()));
			std::error_code   ec;
			std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
			{
				std::ofstream stream(file, std::ios::binary | std::ios::trunc);
				stream.write(a_text.data(), static_cast<std::streamsize>(a_text.size()));
				out.written = stream.good();
			}
			const std::string tint = NpcFace::TintPath(a_base);
			const auto        t0 = Clock::now();
			out.loaded = out.written && Core::SkeeLink::LoadPreset(a_actor, load.c_str(), tint.empty() ? nullptr : tint.c_str());
			out.ms = Ms(Clock::now() - t0);
			return out;
		}

		// The save's values over what the load wrote. RaceMenu starts a preset
		// from the race's parts, takes a part only when its race list and its sex
		// fit the character, and draws the head within the load: each part it
		// refused is on the base again now and not on the head. So the head is
		// drawn once more, and the job that reads it waits for the pieces returned
		// (D451).
		std::vector<std::string> PutValues(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_values, bool a_draw, const char* a_what)
		{
			auto refused = NpcPartsBack::NotIn(a_values.heads, NpcSnapshot::Capture(a_base).heads);
			std::erase_if(refused, [](const RE::BGSHeadPart* a_p) { return !a_p || a_p->flags.any(RE::BGSHeadPart::Flag::kIsExtraPart); });
			a_values.PutBack(a_base);
			if (refused.empty()) {
				return {};
			}
			if (a_draw) {
				a_actor->DoReset3D(true);
				a_values.PutBack(a_base);  // RaceMenu writes the preset's face values again as a head is built
			}
			for (const auto* part : refused) {
				spdlog::info("[npc-save] part {:08X} '{}' of {:08X} was left out of {} by RaceMenu - put back, {}", part->GetFormID(),
					part->formEditorID.c_str(), a_base->GetFormID(), a_what,
					a_draw ? "and the head drawn again" : "and drawn when the character's 3D loads");
			}
			return NpcFace::PieceNames(refused);
		}

		// One build of the head, in the order of NpcPutBack::Build.
		struct Step
		{
			RE::Actor*         actor;
			RE::TESNPC*        base;
			const Data::Npc&   n;
			const std::string& why;
			const char*        what;
			Loaded             did{};

			Job  Before() { return MakeJob(actor, n.base, why, true); }
			bool Load(const std::string& a_text)
			{
				did = LoadText(actor, base, a_text);
				return did.loaded;
			}
			std::vector<std::string> Values() { return PutValues(actor, base, ValuesOf(base, n), true, what); }
			void                     Queue(Job a_job) { AddJob(std::move(a_job)); }
		};

		// The whole preset, with the shape, and the save's values over it.
		void PutShape(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_preset, const std::string& a_why)
		{
			const auto it = g_saved.find(a_base->GetFormID());
			if (it == g_saved.end()) {
				return;
			}
			const auto& n = it->second;
			const bool  loaded3D = a_actor->Is3DLoaded();

			// RaceMenu writes the preset's parts and values to the base; the
			// save's go over them, as the edit left them.
			Loaded did;
			if (loaded3D) {
				Step step{ a_actor, a_base, n, a_why, "the head" };
				NpcPutBack::Build(step, a_preset, {});
				did = step.did;
			} else {
				did = LoadText(a_actor, a_base, a_preset);
				PutValues(a_actor, a_base, ValuesOf(a_base, n), false, "the head");
			}
			if (did.loaded) {
				g_shapeOn.insert(n.base);
			}
			const auto values = ValuesOf(a_base, n);
			const bool equal = NpcSnapshot::Capture(a_base).Hash() == values.Hash();
			spdlog::info("[npc-save] put back {:08X} on {:08X} \"{}\" ({}): preset {} bytes {}, load {} in {:.2f} ms; {} head parts, {} pieces "
						 "to paint; values {}; 3D {}",
				n.base, a_actor->GetFormID(), NameOf(a_actor), a_why, a_preset.size(), did.written ? "written" : "NOT WRITTEN",
				did.loaded ? "returned true" : "returned FALSE", did.ms, values.heads.size(), n.paint.size(),
				equal ? "as saved" : "DIFFER from the save",
				loaded3D ? "loaded - painted and its shape measured once rebuilt" : "not loaded - painted when it loads");
		}

		// Puts the saved edit on the character. After a load (a_measure) the head
		// is built without its shape first, once for each edit, and read: the
		// shape that comes back is measured against it. That first preset also
		// takes the place of one RaceMenu still had from before the load, when
		// BeforeLoad could not.
		void Put(RE::Actor* a_actor, RE::TESNPC* a_base, const Data::Npc& a_n, const char* a_why, bool a_measure)
		{
			const auto id = a_base->GetFormID();
			g_pristine.try_emplace(a_base, NpcSnapshot::Capture(a_base));
			g_refs[a_base] = a_actor->GetFormID();
			g_ids[a_base] = id;
			int lent = 0;
			for (const auto& l : a_n.lends) {
				auto* part = RE::TESForm::LookupByID<RE::BGSHeadPart>(l.part);
				lent += NpcFace::LendAgain(a_base, part, l.index, l.path.c_str()) ? 1 : 0;
			}

			// Loading a preset writes the body in it, and this one was written the
			// day her face was last rebuilt. RaceMenu keeps every character's body
			// in the save by itself, so hers is taken from what it has now.
			std::string preset = NpcBodyData::BodyFrom(a_n.preset, NpcBody::PresetText(a_actor, a_base));
			const bool  ownBody = !preset.empty();
			if (!ownBody) {
				preset = a_n.preset;
			}

			const bool  stale = g_stale.erase(id) > 0;
			const bool  sculpt = HasSculpt(a_n);
			const bool  first = a_measure && sculpt && a_actor->Is3DLoaded() && !PlainOf(a_n);
			// With one from before the load still mapped, this one has no body either:
			// a text both had would be let go of twice.
			std::string plain = stale ? NpcShapeBack::Bare(preset) : first ? NpcShapeBack::Plain(preset) : std::string();
			spdlog::info("[npc-save] putting back {:08X} ({}): body: {}, {} lent morph files, shape of its own: {}{}{}", id, a_why,
				ownBody ? "the character's own" : "the save's (hers could not be read)", lent, sculpt ? "yes" : "no",
				stale ? ", RaceMenu still has its preset from before the load" : "",
				plain.empty() ? (first || stale ? ", the preset could not be read to take the shape out" : "") :
				first         ? ", the head without it goes first, to measure" :
								", one without it goes first, to let go of that one");
			if (!plain.empty()) {
				Loaded did;
				if (first) {
					// The parts RaceMenu refuses are on this head too: the shape of
					// one of them is measured like any other's.
					const std::string why = a_why;
					Step              step{ a_actor, a_base, a_n, why, "the head without the shape" };
					if (NpcPutBack::Build(step, plain, preset)) {
						return;  // EndPlain puts the whole preset on, from Tick
					}
					did = step.did;
				} else {
					did = LoadText(a_actor, a_base, plain);
				}
				ValuesOf(a_base, a_n).PutBack(a_base);  // PutShape follows, and draws
				if (!did.loaded) {
					spdlog::warn("[npc-save] {:08X}: the preset without the shape was not taken (file {})", id, did.written ? "written" : "NOT WRITTEN");
				}
			}
			PutShape(a_actor, a_base, preset, a_why);
		}

		void Apply(const Data::Npc& a_n, const char* a_why)
		{
			auto* base = RE::TESForm::LookupByID<RE::TESNPC>(a_n.base);
			if (!base) {
				spdlog::warn("[npc-save] {:08X} is not a character's base any more - its edit is dropped", a_n.base);
				return;
			}
			g_saved[a_n.base] = a_n;
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_n.ref);
			if (!actor || actor->IsPlayerRef() || actor->GetActorBase() != base) {
				g_waiting.insert(a_n.base);
				spdlog::info("[npc-save] {:08X}: its character {:08X} is not there ({}) - put back when a character of this base loads",
					a_n.base, a_n.ref, !actor ? "no such reference" : actor->IsPlayerRef() ? "the player" : "another base");
				return;
			}
			Put(actor, base, a_n, a_why, true);
		}

		// ---- back to the package ----------------------------------------------------------

		class ClearDone : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			ClearDone(RE::FormID a_base, RE::FormID a_ref) :
				_base(a_base), _ref(a_ref) {}

			void operator()(RE::BSScript::Variable) override
			{
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(_ref);
				const bool reset = actor && actor->Is3DLoaded();
				if (reset) {
					actor->DoReset3D(true);
				}
				spdlog::info("[npc-save] rollback {:08X}: CharGen.ClearPreset returned; {}", _base,
					reset ? std::format("DoReset3D(true) on {:08X}", _ref) : std::string("its character is not loaded - nothing to rebuild"));
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			RE::FormID _base;
			RE::FormID _ref;
		};

		void RollBack(const RE::TESNPC* a_base, const char* a_why)
		{
			auto* base = const_cast<RE::TESNPC*>(a_base);
			g_pristine[a_base].PutBack(base);
			const auto ref = g_refs.contains(a_base) ? g_refs[a_base] : 0u;
			auto*      vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			bool       sent = false;
			if (vm) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new ClearDone(base->GetFormID(), ref));
				auto*                                                    args = RE::MakeFunctionArguments(static_cast<RE::TESNPC*>(base));
				sent = vm->DispatchStaticCall("CharGen", "ClearPreset", args, callback);
			}
			spdlog::info("[npc-save] rollback {:08X} ({}): the loaded save does not have its edit - the values it had before are back, "
						 "CharGen.ClearPreset dispatched: {}",
				base->GetFormID(), a_why, sent);
		}

		// ---- the co-save ------------------------------------------------------------------

		void OnSave(SKSE::SerializationInterface* a_intfc)
		{
			const Hold             hold("save");
			std::vector<Data::Npc> list;
			std::set<RE::FormID>   done;
			std::string            names;
			std::uint32_t          dropped = 0;
			for (auto* base : NpcFace::FinishedBases()) {
				Data::Npc n;
				if (!NpcFace::Persisted(base, n)) {
					spdlog::info("[npc-save] save: {:08X} has no preset to keep - not saved", base->GetFormID());
					++dropped;
					continue;
				}
				if (base->IsDynamicForm()) {
					// A base the game made in memory (a levelled character): its id
					// means nothing in another load (D389).
					spdlog::info("[npc-save] save: {:08X} not saved - a base made in memory, its edit goes with this load only", base->GetFormID());
					++dropped;
					continue;
				}
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(n.ref);
				if (!actor || actor->GetActorBase() != base) {
					// D389: a generic character that is gone takes its edit along.
					spdlog::info("[npc-save] save: {:08X} not saved - its character {:08X} is gone", base->GetFormID(), n.ref);
					++dropped;
					continue;
				}
				TakeValues(base, n);
				n.generic = !base->IsUnique();
				done.insert(n.base);
				names += std::format("{}{:08X}{}", names.empty() ? "" : " ", n.base, n.generic ? " (generic)" : "");
				list.push_back(std::move(n));
			}
			for (const auto& [id, n] : g_saved) {
				if (!done.contains(id)) {
					names += std::format("{}{:08X}{}", names.empty() ? "" : " ", id, g_waiting.contains(id) ? " (from the save, waiting)" : " (from the save)");
					list.push_back(n);
				}
			}
			if (list.empty()) {
				spdlog::info("[npc-save] save: no edited NPC - no record{}", dropped ? std::format(" ({} dropped)", dropped) : std::string());
				return;
			}
			const std::string blob = Data::Encode(list);
			if (!a_intfc->OpenRecord(kRecord, Data::kVersion)) {
				spdlog::error("[npc-save] save: could not open the record - the edits are NOT in this save");
				return;
			}
			const auto size = static_cast<std::uint32_t>(blob.size());
			const bool ok = a_intfc->WriteRecordData(size) && a_intfc->WriteRecordData(blob.data(), size);
			spdlog::info("[npc-save] save: {} edited NPC(s), {} bytes{}: {}{}", list.size(), size, ok ? "" : " - WRITE FAILED", names,
				dropped ? std::format(" ({} dropped)", dropped) : std::string());
		}

		bool OnLoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t)
		{
			if (a_type != kRecord) {
				return false;
			}
			const Hold hold("load");
			g_loaded.clear();
			g_readDropped = 0;
			if (a_version != Data::kVersion) {
				spdlog::warn("[npc-save] load: record version {} is not {} - skipped", a_version, Data::kVersion);
				return true;
			}
			std::uint32_t size = 0;
			std::string   blob;
			if (a_intfc->ReadRecordData(size) != sizeof(size) || size > Data::kMaxText * 4u) {
				spdlog::warn("[npc-save] load: the record has no size - skipped");
				return true;
			}
			blob.resize(size);
			if (size && a_intfc->ReadRecordData(blob.data(), size) != size) {
				spdlog::warn("[npc-save] load: the record is shorter than it says - skipped");
				return true;
			}
			std::vector<Data::Npc> list;
			if (!Data::Decode(blob, list)) {
				spdlog::warn("[npc-save] load: the record could not be read ({} bytes) - skipped", size);
				return true;
			}
			const auto resolve = [&](std::uint32_t& a_id) {
				RE::FormID now = 0;
				if (!a_id) {
					return true;
				}
				if (!a_intfc->ResolveFormID(a_id, now)) {
					return false;
				}
				a_id = now;
				return true;
			};
			for (auto& n : list) {
				const auto was = n.base;
				if (!resolve(n.base) || !resolve(n.ref)) {
					spdlog::warn("[npc-save] load: {:08X} no longer resolves (its plugin is gone?) - dropped", was);
					++g_readDropped;
					continue;
				}
				std::erase_if(n.heads, [&](std::uint32_t& a_id) { return !resolve(a_id); });
				if (!resolve(n.hairColor)) {
					n.hairColor = 0;
				}
				if (!resolve(n.faceDetails)) {
					n.faceDetails = 0;
				}
				std::erase_if(n.lends, [&](Data::Lend& a_l) { return !resolve(a_l.part); });
				g_loaded.push_back(std::move(n));
			}
			spdlog::info("[npc-save] load: {} edited NPC(s) read, {} bytes{}", g_loaded.size(), size,
				g_readDropped ? std::format(", {} dropped", g_readDropped) : std::string());
			return true;
		}

		void OnRevert(SKSE::SerializationInterface*)
		{
			const Hold hold("revert");
			g_loaded.clear();
			g_readDropped = 0;
		}

		// ---- the 3D loads -------------------------------------------------------------------

		void OnLoaded(RE::FormID a_id)
		{
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!actor || actor->IsPlayerRef()) {
				return;
			}
			auto* base = actor->GetActorBase();
			if (!base) {
				return;
			}
			const auto id = base->GetFormID();
			if (g_waiting.contains(id)) {
				const auto it = g_saved.find(id);
				if (it != g_saved.end()) {
					g_waiting.erase(id);
					auto n = it->second;
					n.ref = actor->GetFormID();
					it->second.ref = n.ref;
					Put(actor, base, n, "its character loaded", true);
				}
				return;
			}
			if (Npc::Active() || NpcFace::Working(base)) {
				return;  // the session builds and paints the head itself
			}
			std::vector<Data::Paint> plan;
			if (!PlanOf(base, plan)) {
				return;
			}
			const auto it = g_saved.find(id);
			const bool waits = std::any_of(g_jobs.begin(), g_jobs.end(), [&](const Job& a_j) { return a_j.base == id && a_j.needChange; });
			if (!waits && it != g_saved.end() && !NpcFace::Has(base) && HasSculpt(it->second) && !PlainOf(it->second) && actor->Is3DLoaded()) {
				// Put back while it had no 3D: measured now, the first time it has.
				const auto n = it->second;
				Put(actor, base, n, "its 3D loaded for the first time since the load", true);
				return;
			}
			QueuePaint(actor, id, "its 3D loaded");
		}

		// The task of a 3D that loaded.
		void OnLoadedTask(RE::FormID a_id)
		{
			if (!g_gate.TryEnter()) {
				std::scoped_lock lock(g_lateLock);
				g_late.push_back(a_id);
				return;
			}
			const Out out;
			if (!g_loading) {
				OnLoaded(a_id);
			}
		}

		class LoadedSink : public RE::BSTEventSink<RE::TESObjectLoadedEvent>
		{
		public:
			static LoadedSink* GetSingleton()
			{
				static LoadedSink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* a_event, RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
			{
				if (!a_event || !a_event->loaded || !g_watch) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const RE::FormID id = a_event->formID;
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([id]() { OnLoadedTask(id); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void InstallCosave()
	{
		Core::ActorSkin::AddCosaveRecord(&OnSave, &OnLoadRecord, &OnRevert);
		spdlog::info("[npc-save] co-save record registered");
	}

	void Install()
	{
		static bool installed = false;
		if (installed) {
			return;
		}
		installed = true;
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESObjectLoadedEvent>(LoadedSink::GetSingleton());
		} else {
			spdlog::warn("[npc-save] no script event source - a reloaded 3D is not painted again");
		}
		Session::OnTick(&Tick);
		spdlog::info("[npc-save] installed");
	}

	void BeforeLoad(const char* a_why)
	{
		const Hold hold(a_why);
		g_loading = true;
		g_framesLoading = 0;

		// RaceMenu files the paths of a sculpt, and the texts of a body, in a
		// table of its own, cleared by every load; the presets it maps to bases
		// are not. One that stays mapped lets go of its texts when the next one
		// takes its place, after the load, and takes them out of the new table by
		// their content: the new preset's sculpt is then filed under a path that
		// is not found, and its shape is not drawn; and a text the save had just
		// brought for anybody else goes too. So the place is taken now, by a
		// preset with no such text (D447).
		int released = 0, left = 0;
		for (const auto& [pointer, before] : g_pristine) {
			const auto id = g_ids.contains(pointer) ? g_ids[pointer] : 0u;
			auto*      base = id ? RE::TESForm::LookupByID<RE::TESNPC>(id) : nullptr;
			if (!base || base != pointer || (!NpcFace::Has(base) && !g_saved.contains(id))) {
				continue;  // gone, or cancelled: RaceMenu has no preset of it
			}
			auto*       actor = RE::TESForm::LookupByID<RE::Actor>(g_refs.contains(pointer) ? g_refs[pointer] : 0u);
			std::string text;
			{
				std::ifstream in(PresetFile(id), std::ios::binary);
				text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			}
			const std::string bare = NpcShapeBack::Bare(text);
			Loaded            did;
			if (actor && actor->GetActorBase() == base && !bare.empty()) {
				const auto values = NpcSnapshot::Capture(base);
				did = LoadText(actor, base, bare);
				values.PutBack(base);
			}
			if (did.loaded) {
				++released;
				g_stale.erase(id);
			} else {
				++left;
				g_stale.insert(id);
			}
			spdlog::info("[npc-save] before the load: {:08X} \"{}\" - {}", id, NameOf(actor),
				did.loaded     ? std::format("its preset in RaceMenu gave its place to one without shape or body, in {:.2f} ms", did.ms) :
				!actor         ? std::string("its character is not there: its preset in RaceMenu stays, and goes when the edit is put back") :
				bare.empty()   ? std::string("its preset file could not be read: the one in RaceMenu stays, and goes when the edit is put back") :
								 std::string("RaceMenu did not take the preset without shape: the old one goes when the edit is put back"));
		}
		g_jobs.clear();
		if (released + left > 0) {
			spdlog::info("[npc-save] before the load ({}): {} preset(s) let go of, {} left for after it", a_why, released, left);
		}
	}

	bool PuttingBack(const RE::TESNPC* a_base)
	{
		if (!a_base) {
			return false;
		}
		if (!g_gate.TryEnter()) {
			return true;
		}
		const Out out;
		return g_loading || std::any_of(g_jobs.begin(), g_jobs.end(), [&](const Job& a_j) { return a_j.base == a_base->GetFormID() && !a_j.then.empty(); });
	}

	void AfterLoad(const char* a_why)
	{
		const Hold hold(a_why);
		g_framesOff = 0;
		g_loading = false;
		{
			std::scoped_lock lock(g_lateLock);
			g_late.clear();  // all the save has is put back below
		}
		std::set<RE::FormID> saved;
		for (const auto& n : g_loaded) {
			saved.insert(n.base);
		}
		std::uint32_t                  rolled = 0;
		std::vector<const RE::TESNPC*> done;
		for (const auto& [base, before] : g_pristine) {
			NpcFace::Forget(base);  // by pointer only
			const auto id = g_ids.contains(base) ? g_ids[base] : 0u;
			if (!saved.contains(id)) {
				g_stale.erase(id);  // ClearPreset, below, lets go of it by itself
			}
			if (!id || RE::TESForm::LookupByID<RE::TESNPC>(id) != base) {
				spdlog::info("[npc-save] {:08X}: the base is gone with the load (made in memory) - nothing to put back", id);
				done.push_back(base);
				continue;
			}
			if (Data::StepFor(true, saved.contains(id)) == Data::Step::kRollBack) {
				RollBack(base, a_why);
				++rolled;
				done.push_back(base);  // back to the package: untouched again
			}
		}
		for (const auto* base : done) {
			g_pristine.erase(base);
			g_refs.erase(base);
			g_ids.erase(base);
		}
		g_jobs.clear();
		g_saved.clear();
		g_waiting.clear();
		g_shapeOn.clear();
		g_again.clear();
		g_watch = !g_loaded.empty();
		for (const auto& n : g_loaded) {
			Apply(n, a_why);
		}
		spdlog::info("[npc-save] after the load ({}): {} edited NPC(s) in the save, {} put back on their character now, {} waiting for "
					 "theirs, {} rolled back to the package, {} dropped when read",
			a_why, g_loaded.size(), g_loaded.size() - g_waiting.size(), g_waiting.size(), rolled, g_readDropped);
		const std::uint32_t during = g_framesLoading;
		const std::uint32_t off = g_framesOff;
		spdlog::info("[npc-save] after the load: done on thread {}; {} frame(s) came while the game loaded and {} while this put back, held off{}",
			Thread(), during, off, during + off > 0 ? std::format(", on thread {}", g_frameThread.load()) : std::string());
		g_loaded.clear();
	}

	void Touched(const RE::TESNPC* a_base, const NpcSnapshot& a_before, RE::FormID a_ref)
	{
		if (!a_base) {
			return;
		}
		const Hold hold("first edit");
		g_pristine.try_emplace(a_base, a_before);
		g_refs[a_base] = a_ref;
		g_ids[a_base] = a_base->GetFormID();
	}

	bool Has(const RE::TESNPC* a_base)
	{
		const Hold hold("look");
		return a_base && g_saved.contains(a_base->GetFormID());
	}

	bool Reapply(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_why)
	{
		if (!a_actor || !a_base) {
			return false;
		}
		const Hold hold(a_why);
		const auto it = g_saved.find(a_base->GetFormID());
		if (it == g_saved.end()) {
			return false;
		}
		// Within a session, and the map is of this load: straight on.
		const auto n = it->second;
		Put(a_actor, a_base, n, a_why, false);
		return true;
	}
}
