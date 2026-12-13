// NpcSnapshot.h
// Lifecast
//
// A copy of the fields of a TESNPC the editor may write over an NPC (D389),
// and putting it back exactly: what was empty is empty again, and the head
// part list has the same parts in the same order.

#pragma once

namespace Lifecast::Edit
{
	struct NpcSnapshot
	{
		bool                          have{ false };
		bool                          hasFace{ false };
		std::array<float, 19>         morphs{};
		std::array<std::int32_t, 4>   parts{};
		std::vector<RE::BGSHeadPart*> heads;
		float                         weight{ 0.0f };
		float                         height{ 0.0f };
		bool                          hasHrd{ false };
		RE::BGSColorForm*             hairColor{ nullptr };
		RE::Color                     hairRgb{};  // what that form held; not written back, the form may be shared
		RE::BGSTextureSet*            faceDetails{ nullptr };
		RE::Color                     bodyTint{};

		static NpcSnapshot Capture(const RE::TESNPC* a_npc);

		// Writes the copy back. Returns whether the head part list had to change.
		bool PutBack(RE::TESNPC* a_npc) const;

		// The part of a type, or null.
		RE::BGSHeadPart* Part(RE::BGSHeadPart::HeadPartType a_type) const;

		// Equal fields, equal hash.
		std::uint64_t Hash() const;
	};

	// Writes the head part list whole, in this order.
	void SetHeadParts(RE::TESNPC* a_npc, const std::vector<RE::BGSHeadPart*>& a_heads);
}
