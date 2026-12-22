// powerofthree's ENB Lights For Effect Shaders - the off-game checks of EnbShaderLightsText.h (master: Tools\Shared Plugin Code, every copy
// kept equal by shared code sync.py)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file.
//
// Run by each carrying plugin's own tests; Run adds kCount to the test's floor.
#pragma once

#include "EnbShaderLightsText.h"

#include <limits>
#include <sstream>

namespace EnbShaderLightsChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	inline constexpr int kCount = 9;

#define ENBL_CHECK(x) a_check((x), #x, __LINE__)

	inline void Run(Check a_check)
	{
		using namespace EnbShaderLightsText;
		const auto valid = [](const char* a_text) {
			std::istringstream in(a_text);
			return ValidActors(in);
		};
		// a missing file or key is the player only (its default, upstream validActors{ 0 }); a note line is no value; the last copy wins
		ENBL_CHECK(valid("") == 0 && valid("[Settings]\nValid Actors = 0\n") == 0 && valid("[settings]\n  valid actors=2\n") == 2 &&
				   valid("[Settings]\n;Valid Actors = 0\nValid Actors = 2\n") == 2 && valid("[Settings]\nValid Actors = 2\nValid Actors = 1\n") == 1);
		// [Settings] only: a key in no section or in another section is not read
		ENBL_CHECK(valid("Valid Actors = 2\n") == 0 && valid("[Settings]\nValid Actors = 1\n[Other]\nValid Actors = 2\n") == 1 &&
				   valid("[Other]\nValid Actors = 2\n[ Settings ]\nValid Actors = 1\n") == 1);
		// a UTF-8 mark at the start reads as no mark; before a sectionless key it still reads nothing
		ENBL_CHECK(valid("\xEF\xBB\xBF[Settings]\nValid Actors = 1\n") == 1 && valid("\xEF\xBB\xBFValid Actors = 2\n") == 0);
		// std::stoul's reading: the leading number counts, whatever follows ("0 1" is 0); a value with no leading number is the default
		ENBL_CHECK(valid("[Settings]\nValid Actors = 1 ; followers\n") == 1 && valid("[Settings]\nValid Actors = 1oops\n") == 1 &&
				   valid("[Settings]\nValid Actors = 2\nValid Actors = 0 1\n") == 0 && valid("[Settings]\nValid Actors = oops\n") == 0 &&
				   valid("[Settings]\nValid Actors = +2\n") == 2 && valid("[Settings]\nValid Actors = 99999999999\n") == 0);
		// std::stoul's wrap and range: "-1" and a value past an int's range read as the largest int (a use compares with >= 1 or >= 2, never == 2);
		// "-0" is 0
		constexpr int most = (std::numeric_limits<int>::max)();
		ENBL_CHECK(valid("[Settings]\nValid Actors = -1\n") == most && valid("[Settings]\nValid Actors = 4294967295\n") == most &&
				   valid("[Settings]\nValid Actors = 2147483648\n") == most && valid("[Settings]\nValid Actors = -0\n") == 0 &&
				   valid("[Settings]\nValid Actors = 2147483647\n") == most);
		// a name with the space dropped is another key
		ENBL_CHECK(valid("[Settings]\nValidActors = 2\n") == 0);
		// every line end CSimpleIni takes, and a last line with none
		ENBL_CHECK(valid("[Settings]\rValid Actors=2\r") == 2 && valid("[Settings]\r\nValid Actors=1\r\n") == 1 && valid("[Settings]\nValid Actors=2") == 2);
		// its own shader test
		ENBL_CHECK(TakesShader(false, 40.0f) && !TakesShader(true, 40.0f) && !TakesShader(false, 0.0f));
		// its light models, any case and slash, from the model root with or without the meshes folder; not another model, not its folder deeper
		ENBL_CHECK(IsItsModel("Effects\\ENBLightForEffectShaders\\Ward.nif") && IsItsModel("meshes/effects/enblightforeffectshaders/fire.nif") &&
				   !IsItsModel("Effects\\GhostFX.nif") && !IsItsModel("Effects/MyEffects/ENBLightForEffectShaders/fire.nif"));
	}

#undef ENBL_CHECK
}
