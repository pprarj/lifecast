// NpcSnapshot.cpp
// Lifecast

#include "Edit/NpcSnapshot.h"

namespace Lifecast::Edit
{
	NpcSnapshot NpcSnapshot::Capture(const RE::TESNPC* a_npc)
	{
		NpcSnapshot s;
		if (!a_npc) {
			return s;
		}
		s.have = true;
		if (a_npc->faceData) {
			s.hasFace = true;
			for (std::size_t i = 0; i < s.morphs.size(); ++i) {
				s.morphs[i] = a_npc->faceData->morphs[i];
			}
			for (std::size_t i = 0; i < s.parts.size(); ++i) {
				s.parts[i] = a_npc->faceData->parts[i];
			}
		}
		if (a_npc->headParts) {
			for (std::int8_t i = 0; i < a_npc->numHeadParts; ++i) {
				s.heads.push_back(a_npc->headParts[i]);
			}
		}
		s.weight = a_npc->weight;
		s.height = a_npc->height;
		if (const auto* hrd = a_npc->headRelatedData) {
			s.hasHrd = true;
			s.hairColor = hrd->hairColor;
			s.hairRgb = s.hairColor ? s.hairColor->color : RE::Color{};
			s.faceDetails = hrd->faceDetails;
		}
		s.bodyTint = a_npc->bodyTintColor;
		return s;
	}

	void SetHeadParts(RE::TESNPC* a_npc, const std::vector<RE::BGSHeadPart*>& a_heads)
	{
		if (!a_npc || a_heads.size() > 127) {
			return;
		}
		const auto n = static_cast<std::int8_t>(a_heads.size());
		if (!a_npc->headParts || a_npc->numHeadParts != n) {
			auto** list = n > 0 ? static_cast<RE::BGSHeadPart**>(RE::malloc(a_heads.size() * sizeof(RE::BGSHeadPart*))) : nullptr;
			if (n > 0 && !list) {
				return;
			}
			auto** old = a_npc->headParts;
			a_npc->headParts = list;
			a_npc->numHeadParts = n;
			if (old) {
				RE::free(old);
			}
		}
		for (std::size_t i = 0; i < a_heads.size(); ++i) {
			a_npc->headParts[i] = a_heads[i];
		}
	}

	bool NpcSnapshot::PutBack(RE::TESNPC* a_npc) const
	{
		if (!a_npc || !have) {
			return false;
		}
		if (hasFace && a_npc->faceData) {
			for (std::size_t i = 0; i < morphs.size(); ++i) {
				a_npc->faceData->morphs[i] = morphs[i];
			}
			for (std::size_t i = 0; i < parts.size(); ++i) {
				a_npc->faceData->parts[i] = parts[i];
			}
		}
		const bool changed = Capture(a_npc).heads != heads;
		if (changed) {
			SetHeadParts(a_npc, heads);
		}
		a_npc->weight = weight;
		a_npc->height = height;
		if (!a_npc->headRelatedData && (hairColor || faceDetails)) {
			a_npc->headRelatedData = new RE::TESNPC::HeadRelatedData();
		}
		if (a_npc->headRelatedData) {
			a_npc->headRelatedData->hairColor = hairColor;
			a_npc->headRelatedData->faceDetails = faceDetails;
		}
		a_npc->bodyTintColor = bodyTint;
		return changed;
	}

	RE::BGSHeadPart* NpcSnapshot::Part(RE::BGSHeadPart::HeadPartType a_type) const
	{
		for (auto* p : heads) {
			if (p && p->type.get() == a_type) {
				return p;
			}
		}
		return nullptr;
	}

	// FNV-1a over the copied fields.
	std::uint64_t NpcSnapshot::Hash() const
	{
		std::uint64_t h = 1469598103934665603ull;
		const auto    mix = [&h](const void* a_p, std::size_t a_n) {
			const auto* b = static_cast<const std::uint8_t*>(a_p);
			for (std::size_t i = 0; i < a_n; ++i) {
				h ^= b[i];
				h *= 1099511628211ull;
			}
		};
		mix(&hasFace, sizeof(hasFace));
		mix(morphs.data(), sizeof(float) * morphs.size());
		mix(parts.data(), sizeof(std::int32_t) * parts.size());
		for (const auto* p : heads) {
			const std::uint32_t id = p ? p->GetFormID() : 0;
			mix(&id, sizeof(id));
		}
		mix(&weight, sizeof(weight));
		mix(&height, sizeof(height));
		const std::uint32_t hair = hairColor ? hairColor->GetFormID() : 0;
		const std::uint32_t det = faceDetails ? faceDetails->GetFormID() : 0;
		mix(&hair, sizeof(hair));
		mix(&det, sizeof(det));
		mix(&bodyTint, sizeof(bodyTint));
		return h;
	}
}
