// Shared by Illuminated, RELight - Spell Lighting NG and Dynamic Wards (the master: Tools\Shared Plugin Code\ActiveEffects.h)
// GPL-3.0-or-later; see each plugin's license file.
//
// The magic effects on someone, by the game's own visitor (MagicTarget::VisitEffects, 33756 / 34540): the one way that reads them on
// every game. Skyrim VR keeps them in another kind of list, so CommonLib's GetActiveEffectList has none to hand out there.

#pragma once

#include <RE/Skyrim.h>

#include <exception>
#include <utility>

namespace ActiveEffects
{
	// a_look(RE::ActiveEffect&) for each effect, inactive and dispelled ones too, until it answers false. It may not add or end an effect
	template <class F>
	void ForEach(RE::MagicTarget* a_target, F&& a_look)
	{
		struct Visitor final : RE::MagicTarget::ForEachActiveEffectVisitor
		{
			explicit Visitor(F& a_each) :
				look(a_each) {}

			RE::BSContainer::ForEachResult Accept(RE::ActiveEffect* a_effect) override
			{
				// nothing of ours is thrown through the game's walk
				try {
					return a_effect && !look(*a_effect) ? RE::BSContainer::ForEachResult::kStop : RE::BSContainer::ForEachResult::kContinue;
				} catch (...) {
					thrown = std::current_exception();
					return RE::BSContainer::ForEachResult::kStop;
				}
			}

			F&                 look;
			std::exception_ptr thrown;
		};
		if (!a_target) {
			return;
		}
		Visitor visitor{ a_look };
		a_target->VisitEffects(visitor);
		if (visitor.thrown) {
			std::rethrow_exception(std::exchange(visitor.thrown, nullptr));
		}
	}

	// whether it is still on a_target: an address kept since an earlier walk is only compared, never read
	[[nodiscard]] inline bool Has(RE::MagicTarget* a_target, const RE::ActiveEffect* a_effect)
	{
		bool there = false;
		ForEach(a_target, [&](const RE::ActiveEffect& a_one) {
			there = &a_one == a_effect;
			return !there;
		});
		return there;
	}
}
