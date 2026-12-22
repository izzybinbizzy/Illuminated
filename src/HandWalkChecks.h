#pragma once

// The off-game checks of HandWalk.h (no game needed), run by each carrying plugin's own tests: call Run with the test's check function. The
// made-up nodes answer for their reference as the game's do: by climbing to the first node that has one.

#include "HandWalk.h"

#include <string_view>

namespace HandWalkChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	struct Node
	{
		std::string_view name;
		const Node*      parent{ nullptr };
		const char*      owner{ nullptr };

		[[nodiscard]] const char* GetUserData() const { return owner || !parent ? owner : parent->GetUserData(); }
	};

	inline void Run(Check a_check)
	{
		const auto hand = [](const Node& a_node) { return HandWalk::HandPart(a_node.name); };
		const auto held = [hand](const Node& a_node) { return hand(a_node) || HandWalk::WeaponPart(a_node.name); };

		// the reference stands on the root alone, as on the skeletons where no light in the hands was found
		const Node world{ .name = "World" };
		const Node root{ .name = "Player", .parent = &world, .owner = "player" };
		const Node spine{ .name = "NPC Spine2 [Spn2]", .parent = &root };
		const Node forearm{ .name = "NPC L Forearm [LLar]", .parent = &spine };
		const Node leftHand{ .name = "NPC L Hand [LHnd]", .parent = &forearm };
		const Node magic{ .name = "NPC L MagicNode [LMag]", .parent = &leftHand };
		const Node sheath{ .name = "WeaponSword", .parent = &spine };
		const Node view{ .name = "PlayerView", .owner = "player" };
		const Node viewWeapon{ .name = "WEAPON", .parent = &view };

		a_check(HandWalk::BodyHolding(&magic, &root, &view, held) == &root, "a light in the hand is found with the reference on the root alone", __LINE__);
		a_check(HandWalk::BodyHolding(&leftHand, &root, &view, held) == &root, "a light on the hand itself is found", __LINE__);
		a_check(HandWalk::BodyHolding(&sheath, &root, &view, held) == &root, "a light in a sheathed sword is found", __LINE__);
		a_check(HandWalk::BodyHolding(&viewWeapon, &root, &view, held) == &view, "a light in the first-person weapon is found in that body", __LINE__);
		a_check(!HandWalk::BodyHolding(&spine, &root, &view, held), "a glow on the chest is not held", __LINE__);
		a_check(!HandWalk::BodyHolding<Node>(nullptr, &root, &view, held), "a light with no parent is not held", __LINE__);
		a_check(!HandWalk::BodyHolding<Node>(&magic, nullptr, nullptr, held), "nothing is held while no body is loaded", __LINE__);

		// another person, the reference on a node in the middle of the skeleton
		const Node other{ .name = "NPC Root [Root]", .parent = &world, .owner = "somebody" };
		const Node otherArm{ .name = "NPC R Forearm [RLar]", .parent = &other, .owner = "somebody" };
		const Node otherHand{ .name = "NPC R Hand [RHnd]", .parent = &otherArm };
		const Node otherMagic{ .name = "NPC R MagicNode [RMag]", .parent = &otherHand };
		a_check(!HandWalk::BodyHolding(&otherMagic, &root, &view, held), "a light in another person's hand is not the player's", __LINE__);
		a_check(std::string_view{ otherMagic.GetUserData() } == "somebody" && HandWalk::Above(&otherMagic, hand), "a glow under a hand is a hand's though its first node answers for the person",
			__LINE__);
		a_check(std::string_view{ spine.GetUserData() } == "player" && !HandWalk::Above(&spine, hand), "a glow on the chest is a body's", __LINE__);

		// the hand bones of the game's own skeletons: a dragon priest, a Falmer, a hagraven and the werewolf, a dragon
		a_check(HandWalk::HandPart("DragPriestNPC L Hand [LHnd]") && HandWalk::HandPart("NPC R Hand") && HandWalk::HandPart("NPC L Hand [RHnd]") && HandWalk::HandPart("NPC LHand"),
			"a hand is told by its name on every skeleton", __LINE__);
		a_check(!HandWalk::HandPart("NPC L Forearm [LLar]") && !HandWalk::HandPart("MagicEffectsNode") && !HandWalk::HandPart("NPC Spine2 [Spn2]") && !HandWalk::HandPart("") &&
					!HandWalk::HandPart("LanternHandle") && !HandWalk::HandPart("HandFX"),
			"no other bone is a hand", __LINE__);

		a_check(HandWalk::WeaponPart("WEAPON") && HandWalk::WeaponPart("ShieldBack") && HandWalk::WeaponPart("WeaponBow"), "weapon and shield nodes are told by their names", __LINE__);
		a_check(!HandWalk::WeaponPart("NPC Weapon") && !HandWalk::WeaponPart("Weap") && !HandWalk::WeaponPart(""), "no other name is a weapon's", __LINE__);
	}
}
