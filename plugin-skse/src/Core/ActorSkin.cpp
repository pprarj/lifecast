// ActorSkin.cpp
// Lifecast

#include "ActorSkin.h"

#include "Core/SkeeLink.h"

#include <algorithm>
#include <map>
#include <mutex>

namespace Lifecast::Core::ActorSkin
{
	namespace
	{
		constexpr std::uint16_t kKeyTexture = 9;  // kParam_ShaderTexture
		constexpr std::uint32_t kMasks[] = { 0x4, 0x8, 0x1, 0x80 };
		constexpr std::size_t   kTexCount = static_cast<std::size_t>(SkinCatalog::Tex::kCount);

		class StrVisitor : public Skee::IOverrideInterface::GetVariant
		{
		public:
			void Int(const Skee::skee_i32) override {}
			void Float(const float) override {}
			void String(const char* a_s) override
			{
				text = a_s ? a_s : "";
				got = true;
			}
			void Bool(const bool) override {}
			void TextureSet(const Skee::BGSTextureSet*) override {}
			std::string text;
			bool        got = false;
		};

		class StrSetter : public Skee::IOverrideInterface::SetVariant
		{
		public:
			explicit StrSetter(const char* a_s) : s(a_s) {}
			Type        GetType() override { return Type::String; }
			const char* String() override { return s; }
			const char* s;
		};

		Skee::IOverrideInterface* Override()
		{
			auto* map = SkeeLink::GetInterfaceMap();
			auto* iface = map ? map->QueryInterface("Override") : nullptr;
			if (!iface || iface->GetVersion() < Skee::IOverrideInterface::kPluginVersion2) {
				return nullptr;
			}
			return static_cast<Skee::IOverrideInterface*>(iface);
		}

		bool BaseFemale(RE::Actor* a_actor)
		{
			auto* base = a_actor->GetActorBase();
			return base && base->GetSex() == RE::SEX::kFemale;
		}

		Skee::TESObjectREFR* Ref(RE::Actor* a_actor)
		{
			// TESObjectREFR is Actor's first base (offset 0): see SkeeLink.cpp.
			return reinterpret_cast<Skee::TESObjectREFR*>(a_actor);
		}

		std::uint8_t Idx(std::size_t a_i)
		{
			return SkinCatalog::SkeeIndex(static_cast<SkinCatalog::Tex>(a_i));
		}

		bool Read1(Skee::IOverrideInterface* a_ovr, RE::Actor* a_actor, bool a_female, std::uint32_t a_mask, std::uint8_t a_idx,
			std::string& a_out)
		{
			StrVisitor v;
			const bool found = a_ovr->GetSkinOverride(Ref(a_actor), a_female, false, a_mask, kKeyTexture, a_idx, v);
			if (found && v.got) {
				a_out = v.text;
				return true;
			}
			a_out.clear();
			return false;
		}

		std::string Norm(std::string a_s)
		{
			std::replace(a_s.begin(), a_s.end(), '/', '\\');
			std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}

		// "Plugin.esp|0xHEX" or "0xHEX" (Skyrim.esm).
		bool RaceMatches(const std::string& a_spec, RE::TESRace* a_race)
		{
			if (!a_race) {
				return false;
			}
			std::string file = "Skyrim.esm";
			std::string hex = a_spec;
			if (const auto bar = a_spec.find('|'); bar != std::string::npos) {
				file = a_spec.substr(0, bar);
				hex = a_spec.substr(bar + 1);
			}
			char*      end = nullptr;
			const auto local = static_cast<RE::FormID>(std::strtoul(hex.c_str(), &end, 16));
			if (end == hex.c_str()) {
				return false;
			}
			auto* data = RE::TESDataHandler::GetSingleton();
			auto* form = data ? data->LookupForm(local, file) : nullptr;
			return form && form->GetFormID() == a_race->GetFormID();
		}

		// The record: form id -> catalog entry id.
		std::mutex                       g_regLock;
		std::map<RE::FormID, std::string> g_reg;

		void RegSet(RE::FormID a_id, std::string_view a_entry)
		{
			std::lock_guard l(g_regLock);
			g_reg[a_id] = std::string(a_entry);
		}

		void RegErase(RE::FormID a_id)
		{
			std::lock_guard l(g_regLock);
			g_reg.erase(a_id);
		}

		constexpr std::uint32_t kCosaveUid = 'LCST';
		constexpr std::uint32_t kRecSkin = 'SKIN';
		constexpr std::uint32_t kRecVersion = 1;

		// Other modules' records in the same co-save (E29: the edited NPCs).
		struct Extra
		{
			ExtraSave   save;
			ExtraLoad   load;
			ExtraRevert revert;
		};
		std::vector<Extra> g_extra;

		void SaveSkin(SKSE::SerializationInterface* a_intfc)
		{
			std::lock_guard l(g_regLock);
			if (!a_intfc->OpenRecord(kRecSkin, kRecVersion)) {
				spdlog::error("[actor-skin] cosave: could not open the record");
				return;
			}
			const auto n = static_cast<std::uint32_t>(g_reg.size());
			a_intfc->WriteRecordData(n);
			for (const auto& [id, entry] : g_reg) {
				const std::uint32_t formId = id;
				const auto          len = static_cast<std::uint16_t>(entry.size());
				a_intfc->WriteRecordData(formId);
				a_intfc->WriteRecordData(len);
				a_intfc->WriteRecordData(entry.data(), len);
			}
			spdlog::info("[actor-skin] cosave: saved {} actor(s)", n);
		}

		void OnSave(SKSE::SerializationInterface* a_intfc)
		{
			SaveSkin(a_intfc);
			for (const auto& e : g_extra) {
				e.save(a_intfc);
			}
		}

		void OnLoad(SKSE::SerializationInterface* a_intfc)
		{
			std::uint32_t type = 0, version = 0, length = 0;
			std::lock_guard l(g_regLock);
			g_reg.clear();
			while (a_intfc->GetNextRecordInfo(type, version, length)) {
				if (type != kRecSkin) {
					for (const auto& e : g_extra) {
						if (e.load(a_intfc, type, version, length)) {
							break;
						}
					}
					continue;
				}
				if (version != kRecVersion) {
					continue;
				}
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				for (std::uint32_t i = 0; i < n; ++i) {
					std::uint32_t formId = 0;
					std::uint16_t len = 0;
					a_intfc->ReadRecordData(formId);
					a_intfc->ReadRecordData(len);
					std::string entry(len, '\0');
					if (len > 0) {
						a_intfc->ReadRecordData(entry.data(), len);
					}
					RE::FormID now = 0;
					if (!a_intfc->ResolveFormID(formId, now)) {
						spdlog::warn("[actor-skin] cosave: {:08X} no longer resolves - dropped", formId);
						continue;
					}
					g_reg[now] = entry;
				}
				spdlog::info("[actor-skin] cosave: loaded {} actor(s)", g_reg.size());
			}
		}

		void OnRevert(SKSE::SerializationInterface* a_intfc)
		{
			{
				std::lock_guard l(g_regLock);
				g_reg.clear();
			}
			for (const auto& e : g_extra) {
				e.revert(a_intfc);
			}
		}

		void RemoveManaged(Skee::IOverrideInterface* a_ovr, RE::Actor* a_actor, bool a_female)
		{
			for (auto mask : kMasks) {
				for (std::size_t i = 0; i < kTexCount; ++i) {
					a_ovr->RemoveSkinOverride(Ref(a_actor), a_female, false, mask, kKeyTexture, Idx(i));
				}
			}
		}
	}

	const char* ToString(Result a_r)
	{
		switch (a_r) {
		case Result::kOk: return "ok";
		case Result::kNoActor: return "no actor";
		case Result::kNoSkee: return "SKEE Override interface not available";
		case Result::kUnknownEntry: return "unknown entry";
		case Result::kWrongSex: return "wrong sex";
		case Result::kWrongRace: return "wrong race";
		}
		return "?";
	}

	const char* ToString(State a_s)
	{
		switch (a_s) {
		case State::kDefault: return "default";
		case State::kEntry: return "entry";
		case State::kCustom: return "custom";
		case State::kNoSkee: return "no-skee";
		}
		return "?";
	}

	bool Fits(RE::Actor* a_actor, const SkinCatalog::Entry& a_entry)
	{
		if (!a_actor || a_entry.female != BaseFemale(a_actor)) {
			return false;
		}
		if (a_entry.races.empty()) {
			return true;
		}
		auto* race = a_actor->GetRace();
		for (const auto& r : a_entry.races) {
			if (RaceMatches(r, race)) {
				return true;
			}
		}
		return false;
	}

	Result Apply(RE::Actor* a_actor, std::string_view a_id, std::string& a_why)
	{
		a_why.clear();
		if (!a_actor) {
			a_why = "no actor";
			return Result::kNoActor;
		}
		auto* ovr = Override();
		if (!ovr) {
			a_why = "SKEE Override interface is not there";
			spdlog::warn("[actor-skin] {:08X} \"{}\": {}", a_actor->GetFormID(), a_id, a_why);
			return Result::kNoSkee;
		}
		const auto* entry = SkinCatalog::Find(a_id);
		if (!entry) {
			a_why = "no such entry in the catalog";
			spdlog::warn("[actor-skin] {:08X} \"{}\": {}", a_actor->GetFormID(), a_id, a_why);
			return Result::kUnknownEntry;
		}
		const bool female = BaseFemale(a_actor);
		if (entry->female != female) {
			a_why = std::format("entry is {}, the actor's base is {}", entry->female ? "female" : "male", female ? "female" : "male");
			spdlog::warn("[actor-skin] {:08X} \"{}\" refused: {}", a_actor->GetFormID(), a_id, a_why);
			return Result::kWrongSex;
		}
		if (!entry->races.empty()) {
			auto* race = a_actor->GetRace();
			bool  ok = false;
			for (const auto& r : entry->races) {
				ok = ok || RaceMatches(r, race);
			}
			if (!ok) {
				a_why = "the actor's race is not in the entry's races";
				spdlog::warn("[actor-skin] {:08X} \"{}\" refused: {}", a_actor->GetFormID(), a_id, a_why);
				return Result::kWrongRace;
			}
		}

		RemoveManaged(ovr, a_actor, female);
		std::size_t written = 0;
		for (const auto& part : entry->parts) {
			for (std::size_t i = 0; i < part.tex.size(); ++i) {
				if (part.tex[i].empty()) {
					continue;
				}
				StrSetter s(part.tex[i].c_str());
				ovr->AddSkinOverride(Ref(a_actor), female, false, part.slotMask, kKeyTexture, Idx(i), s);
				++written;
			}
		}
		// What Papyrus' NiOverride.ApplySkinOverrides does.
		ovr->SetSkinProperties(Ref(a_actor), false);
		spdlog::info("[actor-skin] {:08X} \"{}\": {} textures written (isFemale {})", a_actor->GetFormID(), a_id, written, female);
		RegSet(a_actor->GetFormID(), a_id);
		return Result::kOk;
	}

	Result Remove(RE::Actor* a_actor, std::string& a_why)
	{
		a_why.clear();
		if (!a_actor) {
			a_why = "no actor";
			return Result::kNoActor;
		}
		auto* ovr = Override();
		if (!ovr) {
			a_why = "SKEE Override interface is not there";
			spdlog::warn("[actor-skin] {:08X} remove: {}", a_actor->GetFormID(), a_why);
			return Result::kNoSkee;
		}
		RemoveManaged(ovr, a_actor, BaseFemale(a_actor));
		ovr->SetSkinProperties(Ref(a_actor), false);
		spdlog::info("[actor-skin] {:08X} removed (back to the base's skin)", a_actor->GetFormID());
		RegErase(a_actor->GetFormID());
		return Result::kOk;
	}

	Current Read(RE::Actor* a_actor)
	{
		Current cur;
		auto*   ovr = a_actor ? Override() : nullptr;
		if (!ovr) {
			cur.state = State::kNoSkee;
			return cur;
		}
		const bool female = BaseFemale(a_actor);
		bool       any = false;
		Read1(ovr, a_actor, female, 0x4, Idx(0), cur.diffuse);
		Read1(ovr, a_actor, female, 0x4, Idx(1), cur.normal);

		// What SKEE holds for every slot and texture kind this module writes,
		// as SKEE answers it: "found" is its return value, and a found
		// override whose visitor got no string is shown as such. An override
		// counts as present when SKEE says it found one, with or without text.
		std::string firstDiffuse, firstNormal;
		for (auto mask : kMasks) {
			for (std::size_t i = 0; i < kTexCount; ++i) {
				StrVisitor v;
				const bool found = ovr->GetSkinOverride(Ref(a_actor), female, false, mask, kKeyTexture, Idx(i), v);
				if (!found) {
					continue;
				}
				any = true;
				cur.raw += std::format("{:#x}/{}={} ", mask, static_cast<int>(Idx(i)), v.got ? "\"" + v.text + "\"" : std::string("(found, no string)"));
				if (v.got && i == 0 && firstDiffuse.empty()) {
					firstDiffuse = v.text;
				}
				if (v.got && i == 1 && firstNormal.empty()) {
					firstNormal = v.text;
				}
			}
		}
		if (!any) {
			cur.state = State::kDefault;
			return cur;
		}
		// An entry matches when every texture it sets reads back the same and
		// nothing else this module could have written is there.
		for (const auto& e : SkinCatalog::Entries()) {
			if (e.female != female) {
				continue;
			}
			bool match = true;
			for (auto mask : kMasks) {
				const SkinCatalog::Part* part = nullptr;
				for (const auto& p : e.parts) {
					if (p.slotMask == mask) {
						part = &p;
					}
				}
				for (std::size_t i = 0; i < kTexCount; ++i) {
					std::string got;
					const bool  has = Read1(ovr, a_actor, female, mask, Idx(i), got);
					const std::string want = part ? part->tex[i] : std::string();
					if (want.empty() ? has : (!has || Norm(got) != Norm(want))) {
						match = false;
					}
				}
			}
			if (match) {
				cur.state = State::kEntry;
				cur.id = e.id;
				return cur;
			}
		}
		// No entry matched: say what SKEE holds anyway, the body's own textures
		// first, then the first of the kind on any other part.
		cur.state = State::kCustom;
		if (cur.diffuse.empty()) {
			cur.diffuse = firstDiffuse;
		}
		if (cur.normal.empty()) {
			cur.normal = firstNormal;
		}
		return cur;
	}

	void InstallCosave()
	{
		const auto* s = SKSE::GetSerializationInterface();
		s->SetUniqueID(kCosaveUid);
		s->SetSaveCallback(OnSave);
		s->SetLoadCallback(OnLoad);
		s->SetRevertCallback(OnRevert);
		spdlog::info("[actor-skin] cosave registered");
	}

	void AddCosaveRecord(ExtraSave a_save, ExtraLoad a_load, ExtraRevert a_revert)
	{
		g_extra.push_back({ a_save, a_load, a_revert });
	}

	void ReapplyAll(const char* a_why)
	{
		std::map<RE::FormID, std::string> todo;
		{
			std::lock_guard l(g_regLock);
			todo = g_reg;
		}
		std::size_t done = 0;
		for (const auto& [formId, entry] : todo) {
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(formId);
			if (!actor) {
				spdlog::warn("[actor-skin] reapply ({}) {:08X} \"{}\": the form is not there - skipped", a_why, formId, entry);
				continue;
			}
			// What SKEE kept, before this module writes anything again.
			const auto before = Read(actor);
			std::string why;
			const auto  r = Apply(actor, entry, why);
			spdlog::info("[actor-skin] reapply ({}) {:08X} \"{}\": SKEE had {} id \"{}\" raw [{}]; now {}{}{}", a_why, formId,
				entry, ToString(before.state), before.id, before.raw, ToString(r), why.empty() ? "" : " - ", why);
			if (r == Result::kOk) {
				++done;
			}
		}
		spdlog::info("[actor-skin] reapply ({}): {} of {} actor(s)", a_why, done, todo.size());
	}
}
