#pragma once

// HandWalk.h - who a light hangs on and by what, read off the nodes above it. The game keeps the person's reference on some node above, on
// many skeletons only on the root, and asking a node for its reference climbs to it (CommonLib NiAVObject.cpp GetUserData): the first node
// asked always answers. So what a walk looks for by name is looked for on every node first, and the reference is asked for after it.
// Game-free: HandWalkChecks.h runs it on made-up nodes.

#include <algorithm>
#include <string_view>

namespace HandWalk
{
	// a_from or a node above it is one a_is names
	template <class Node, class Is>
	[[nodiscard]] bool Above(const Node* a_from, Is&& a_is)
	{
		for (const auto* at = a_from; at; at = at->parent) {
			if (a_is(*at)) {
				return true;
			}
		}
		return false;
	}

	// the one of a person's two bodies a_from hangs under, with a node a_is names between them; null for any other place
	template <class Node, class Is>
	[[nodiscard]] const Node* BodyHolding(const Node* a_from, const Node* a_body, const Node* a_view, Is&& a_is)
	{
		bool held = false;
		for (const auto* at = a_from; at; at = at->parent) {
			held = held || a_is(*at);
			if (at == a_body || at == a_view) {
				return held ? at : nullptr;
			}
		}
		return nullptr;
	}

	// a hand by its bone's name: "NPC L Hand [LHnd]" on a person, "NPC R Hand", "DragPriestNPC L Hand [LHnd]" or "NPC L Hand [RHnd]" on others
	[[nodiscard]] constexpr bool HandPart(std::string_view a_name) noexcept
	{
		const auto bone = a_name.find("NPC");
		return bone != std::string_view::npos && a_name.find("Hand", bone) != std::string_view::npos;
	}

	// a held or carried weapon's or shield's node by its name (WEAPON and SHIELD drawn, WeaponSword, ShieldBack and the like put away)
	[[nodiscard]] constexpr bool WeaponPart(std::string_view a_name) noexcept
	{
		const auto starts = [a_name](std::string_view a_head) {
			return a_name.size() >= a_head.size() && std::ranges::equal(a_name.substr(0, a_head.size()), a_head, [](char a_a, char a_b) {
				return (a_a >= 'A' && a_a <= 'Z' ? static_cast<char>(a_a - 'A' + 'a') : a_a) == a_b;
			});
		};
		return starts("weapon") || starts("shield");
	}
}
