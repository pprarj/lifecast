// NpcPreset.cpp
// Lifecast

#include "Preset/NpcPreset.h"

#include "Edit/EditedActor.h"
#include "Edit/Npc.h"
#include "Edit/NpcBodyData.h"
#include "Edit/NpcFace.h"
#include "Edit/NpcSnapshot.h"

namespace Lifecast::Preset::NpcPreset
{
	namespace
	{
		namespace Data = Edit::NpcBodyData;
		using HeadPart = RE::BGSHeadPart;

		constexpr auto kGone = "The character is no longer there.";
		constexpr auto kBusy = "The face is still being rebuilt. Try again in a moment.";

		HeadPart* PartOf(const Data::PresetPart& a_part)
		{
			if (!a_part.editorId.empty()) {
				return RE::TESForm::LookupByEditorID<HeadPart>(a_part.editorId);
			}
			auto* data = RE::TESDataHandler::GetSingleton();
			return data && !a_part.plugin.empty() ? data->LookupForm<HeadPart>(a_part.id, a_part.plugin) : nullptr;
		}

		Data::PartFacts FactsOf(const HeadPart* a_part, const RE::TESRace* a_race)
		{
			Data::PartFacts f;
			if (a_part) {
				f.known = true;
				f.isFace = a_part->type.get() == HeadPart::HeadPartType::kFace;
				f.male = a_part->flags.any(HeadPart::Flag::kMale);
				f.female = a_part->flags.any(HeadPart::Flag::kFemale);
				f.raceOk = a_part->validRaces && a_part->validRaces->HasForm(a_race);
			}
			return f;
		}

		std::string RaceOf(const RE::TESRace* a_race)
		{
			const auto* file = a_race ? a_race->GetFile(0) : nullptr;
			return file ? std::format("{}|{:06X}", file->GetFilename(), a_race->GetLocalFormID()) : std::string();
		}

		bool Female(const RE::TESNPC* a_base) { return a_base->GetSex() == RE::SEX::kFemale; }

		// The parts of the race, then the preset's, as RaceMenu does it: a part
		// of the preset that is not for this sex or race is left out.
		int GiveParts(RE::TESNPC* a_base, const std::vector<HeadPart*>& a_parts)
		{
			auto*                  race = a_base->GetRace();
			const auto*            face = race->faceRelatedData[Female(a_base) ? RE::SEXES::kFemale : RE::SEXES::kMale];
			std::vector<HeadPart*> heads;
			if (face && face->headParts) {
				for (auto* p : *face->headParts) {
					if (p) {
						heads.push_back(p);
					}
				}
			}
			if (!heads.empty()) {
				Edit::SetHeadParts(a_base, heads);
			}
			int given = 0;
			for (auto* p : a_parts) {
				const auto f = FactsOf(p, race);
				if (f.known && f.raceOk && (Female(a_base) ? f.female : f.male)) {
					a_base->ChangeHeadPart(p);
					++given;
				}
			}
			return given;
		}

		std::string Refuse(const std::string& a_name, const char* a_why)
		{
			spdlog::info("[npc-preset] \"{}\" refused on {}: {}", a_name, Edit::EditedActor::Who(), a_why);
			return a_why;
		}
	}

	std::string Apply(const std::string& a_name, const std::string& a_bytes)
	{
		auto* actor = Edit::EditedActor::Get();
		auto* base = Edit::EditedActor::Base();
		if (!actor || !base || !base->GetRace() || !base->faceData) {
			return Refuse(a_name, kGone);
		}
		if (Edit::NpcFace::Busy()) {
			return Refuse(a_name, kBusy);
		}
		const auto face = Data::FaceOf(a_bytes);
		if (!face.read) {
			return Refuse(a_name, "This preset file could not be read.");
		}

		std::vector<HeadPart*>       parts;
		std::vector<Data::PartFacts> facts;
		for (const auto& p : face.parts) {
			auto* part = PartOf(p);
			facts.push_back(FactsOf(part, base->GetRace()));
			if (part) {
				parts.push_back(part);
			} else {
				spdlog::info("[npc-preset] a head part of \"{}\" is not in the game: {}", a_name,
					p.editorId.empty() ? std::format("{}|{:06X}", p.plugin, p.id) : p.editorId);
			}
		}
		const auto race = RaceOf(base->GetRace());
		const auto verdict = face.mark ? Data::Judge(*face.mark, race, Female(base)) : Data::Judge(facts, Female(base));
		spdlog::info("[npc-preset] \"{}\" for {} ({}, {}): judged by {}", a_name, Edit::EditedActor::Who(), race, Female(base) ? "female" : "male",
			face.mark ? std::format("the file's mark ({}, {})", face.mark->race, face.mark->female ? "female" : "male") :
						std::format("{} head parts of {}", parts.size(), face.parts.size()));
		if (verdict != Data::Verdict::kFits) {
			return Refuse(a_name, Data::Text(verdict));
		}

		const int given = GiveParts(base, parts);
		if (face.weight) {
			base->weight = *face.weight;
		}
		if (face.morphs) {
			for (std::size_t i = 0; i < face.morphs->size(); ++i) {
				base->faceData->morphs[i] = (*face.morphs)[i];
			}
		}
		if (face.types) {
			for (std::size_t i = 0; i < face.types->size(); ++i) {
				base->faceData->parts[i] = (*face.types)[i];
			}
		}
		if (face.hairRgb) {
			if (auto* form = Edit::NpcFace::OwnHairColor(base)) {
				form->color.red = static_cast<std::uint8_t>(*face.hairRgb >> 16);
				form->color.green = static_cast<std::uint8_t>(*face.hairRgb >> 8);
				form->color.blue = static_cast<std::uint8_t>(*face.hairRgb);
				base->SetHairColor(form);
			}
		}
		const auto shape = Data::ShapeOf(a_bytes);
		spdlog::info("[npc-preset] \"{}\" on {}: applied - {} head parts, weight {}, RaceMenu sliders {} bytes, sculpt {}; the skin stays the "
					 "character's",
			a_name, Edit::EditedActor::Who(), given, face.weight ? std::format("{:.0f}", *face.weight) : std::string("as it was"),
			shape.custom.size(), shape.sculpt ? std::format("{} bytes", shape.sculpt->size()) : std::string("none"));
		Edit::Npc::TakePreset(shape, a_bytes, "preset loaded");
		return {};
	}

	std::string Write(const std::string& a_name, const std::string& a_file)
	{
		auto* actor = Edit::EditedActor::Get();
		auto* base = Edit::EditedActor::Base();
		const char* why = !actor || !base         ? kGone :
		                  Edit::NpcFace::Busy() ? kBusy :
		                                          nullptr;
		if (why) {
			spdlog::info("[npc-preset] \"{}\" not saved from {}: {}", a_name, Edit::EditedActor::Who(), why);
			return why;
		}
		const bool ok = Edit::NpcFace::SavePresetFile(actor, base, a_file, Data::MarkJson({ RaceOf(base->GetRace()), Female(base) }));
		spdlog::info("[npc-preset] {} \"{}\" from {}", ok ? "saved" : "NOT saved", a_name, Edit::EditedActor::Who());
		return ok ? "" : "RaceMenu did not write the preset.";
	}
}
