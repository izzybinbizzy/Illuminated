// The off-game checks of ShaderText.h (master: Tools\Shared Plugin Code): call Run with the test's check function and add kCount to
// its floor
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.

#pragma once

#include "ShaderText.h"

#include <array>
#include <optional>
#include <string>

namespace ShaderTextChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	// the checks one Run makes (raise it when checks are added)
	inline constexpr int kCount = 75;

#define SHADERTEXT_CHECK(...) a_check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

	inline void Run(Check a_check)
	{
		using ShaderText::Holds;
		constexpr const char* kWord = "InverseSquare";
		// the plain cases: the name in code, in comments, inside another name
		SHADERTEXT_CHECK(Holds("float a = InverseSquare(d);\n", kWord));
		SHADERTEXT_CHECK(!Holds("// InverseSquare is not supported\n/* InverseSquare */ float a;\n", kWord));
		SHADERTEXT_CHECK(!Holds("float a = NotInverseSquare(d) + InverseSquareOff;\n", kWord));
		// a plain 0 is left out, its #else counts, and a nested block inside the 0 goes with it
		SHADERTEXT_CHECK(!Holds("#if 0\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if 0\nx\n#else\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(!Holds("#if 0\n#if 1\nInverseSquare\n#endif\n#endif\n", kWord));
		// a condition that only starts with 0 may hold: its branch counts (#if 0 || 1)
		SHADERTEXT_CHECK(Holds("#if 0 || 1\nInverseSquare\n#endif\n", kWord));
		// a false #elif after a false #if is left out too, and only a true #elif or the #else counts
		SHADERTEXT_CHECK(!Holds("#if 0\nx\n#elif 0\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if 0\nx\n#elif 1\nInverseSquare\n#endif\n", kWord));
		// after a plain nonzero branch every later branch is out; a named condition leaves both of its branches in
		SHADERTEXT_CHECK(!Holds("#if 1\nx\n#else\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#ifdef LIGHT_LIMIT_FIX\nx\n#else\nInverseSquare\n#endif\n", kWord));
		// a line ending in a backslash is joined to the next before comments are read (with \n or \r\n): a note that runs on over
		// a #if 0 takes the #if with it, and a condition written over two lines is one condition
		SHADERTEXT_CHECK(Holds("// note \\\n#if 0\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("// note \\\r\n#if 0\r\nInverseSquare\r\n#endif\r\n", kWord));
		SHADERTEXT_CHECK(Holds("#if 0 \\\n|| 1\nInverseSquare\n#endif\n", kWord));
		// brackets round a number, however many, are the number; two bracketed numbers are an expression
		SHADERTEXT_CHECK(!Holds("#if ((0))\nInverseSquare\n#endif\n", kWord) && !Holds("#if ( (0) )\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if (0) || (1)\nInverseSquare\n#endif\n", kWord) && Holds("#if ((1))\nInverseSquare\n#endif\n", kWord));
		// a UTF-8 byte order mark before the first line leaves its #if a directive
		SHADERTEXT_CHECK(!Holds("\xEF\xBB\xBF#if 0\nInverseSquare\n#endif\n", kWord));
		// a // inside a quoted literal opens no comment
		SHADERTEXT_CHECK(Holds("string s = \"//\"; float a = InverseSquare(d);\n", kWord));
		// a word inside quotes names no identifier (a #define's text, a #pragma message, a #line file name)
		SHADERTEXT_CHECK(!Holds("#define NOTE \"InverseSquare is not supported\"\n", kWord));
		SHADERTEXT_CHECK(!Holds("#pragma message(\"InverseSquare is not supported\")\n#line 1 \"InverseSquare\"\n", kWord));
		SHADERTEXT_CHECK(Holds("#define LABEL \"a \\\" b\" InverseSquare\n", kWord));
		// a lone CR ends a line as LF does: a comment stops there, and a directive is one line
		SHADERTEXT_CHECK(Holds("// note\rfloat InverseSquare(float d) { return d; }\r", kWord));
		SHADERTEXT_CHECK(Holds("#ifndef LLF\r#define LLF\rfloat InverseSquare;\r#endif\r", kWord));
		SHADERTEXT_CHECK(!Holds("#if 0\rInverseSquare\r#endif\r", kWord));
		// a plain hexadecimal or suffixed number is as plain as a decimal one; a name or an expression still may hold
		SHADERTEXT_CHECK(!Holds("#if 0x0\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(!Holds("#if 0X00u\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(!Holds("#if 0x1\nx\n#else\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if 0x\nInverseSquare\n#endif\n", kWord));
		// brackets: round the number in any depth, apart, or not as many on both sides
		SHADERTEXT_CHECK(!Holds("#if ( ( 0 ) )\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if (0) || (1)\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if ((0)\nInverseSquare\n#endif\n", kWord) && Holds("#if ()\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(!Holds("#if " + std::string(200000, '(') + "0" + std::string(200000, ')') + "\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if 1L\nInverseSquare\n#endif\n", kWord));
		// an #include names a file, not the code's identifiers; the code beside it still counts
		SHADERTEXT_CHECK(!Holds("#include <InverseSquare.hlsli>\n", kWord));
		SHADERTEXT_CHECK(!Holds("#include \"InverseSquare.hlsli\"\n", kWord));
		SHADERTEXT_CHECK(Holds("#include <Common.hlsli>\nfloat InverseSquare(float d) { return d; }\n", kWord));
		// many blocks are read in one pass (200,000 of them, several MB; the build's time limit catches a pass that is not linear)
		std::string many;
		many.reserve(200000 * 18 + 32);
		for (int i = 0; i < 200000; ++i) {
			many += "#if 0\nx\n#endif\n";
		}
		many += "InverseSquare\n";
		SHADERTEXT_CHECK(Holds(many, kWord));
		// an add-on that only pulls its code in has code; a guard-only stub, an #undef and comments have none; an #undef names nothing
		using ShaderText::HasCode;
		SHADERTEXT_CHECK(HasCode("#include \"InverseSquareLighting/Implementation.hlsli\"\n"));
		SHADERTEXT_CHECK(!HasCode("#include_disabled \"InverseSquareLighting/Implementation.hlsli\"\n"));
		SHADERTEXT_CHECK(!HasCode("#ifndef ISL_H\n#define ISL_H\n#endif\n"));
		SHADERTEXT_CHECK(!HasCode("// nothing here\n#undef InverseSquare\n"));
		SHADERTEXT_CHECK(HasCode("float a = 1;\n"));
		SHADERTEXT_CHECK(!HasCode("#if 0\n#include \"Implementation.hlsli\"\n#endif\n"));
		// a number in brackets is the number; a macro's own name is no use of it, its body is
		SHADERTEXT_CHECK(!HasCode("#if (0)\nfloat a = 1;\n#endif\n") && !ShaderText::Holds("#if ( 0 )\nInverseSquare\n#endif\n", "InverseSquare"));
		SHADERTEXT_CHECK(!ShaderText::Holds("#define InverseSquare 0\nfloat a = 1;\n", "InverseSquare"));
		SHADERTEXT_CHECK(ShaderText::Holds("#define ISL(f) (f & LightFlags::InverseSquare)\n", "InverseSquare"));
		SHADERTEXT_CHECK(!Holds("float a = d * d;\n#undef InverseSquare\n", kWord));
		// the add-on's feature file: [Info] Version, one Community Shaders reads and no older than 1-1-0, any case, a UTF-8 mark and CR
		// line ends taken; none, an empty or unreadable value, an older one, another section's Version or a note does not load
		SHADERTEXT_CHECK(ShaderText::FeatureIniLoads("[Info]\nVersion = 1-1-0\n") && ShaderText::FeatureIniLoads("\xEF\xBB\xBF[ info ]\r\nversion=2\r\n"));
		SHADERTEXT_CHECK(!ShaderText::FeatureIniLoads("") && !ShaderText::FeatureIniLoads("[Info]\nVersion =\n") &&
						 !ShaderText::FeatureIniLoads("[Other]\nVersion = 1-1\n") && !ShaderText::FeatureIniLoads("[Info]\n; Version = 1-1\n"));
		SHADERTEXT_CHECK(ShaderText::FeatureIniLoads("[Other]\nVersion = 1\n[Info]\nName = x\nVersion = 3-1\n"));
		SHADERTEXT_CHECK(ShaderText::FeatureIniLoads("[Info]\rVersion=1-1-0\r") && !ShaderText::FeatureIniLoads("[Info]\rVersion=1-0-0\r"));
		// a Version given twice: the last one is read, as SimpleIni keeps it - in one [Info] or across two
		SHADERTEXT_CHECK(ShaderText::FeatureIniLoads("[Info]\nVersion = 1-0-0\nVersion = 1-1-0\n") &&
						 !ShaderText::FeatureIniLoads("[Info]\nVersion = 1-1-0\n[Other]\nx = 1\n[Info]\nVersion = 1-0-0\n"));
		SHADERTEXT_CHECK(!ShaderText::FeatureIniLoads("[Info]\nVersion = 1-0-9\n") && !ShaderText::FeatureIniLoads("[Info]\nVersion = 1-1-x\n") &&
						 !ShaderText::FeatureIniLoads("[Info]\nVersion = -1\n") && ShaderText::FeatureIniLoads("[Info]\nVersion = 1.2\n"));
		SHADERTEXT_CHECK(ShaderText::FeatureVersion("1-1-0") == std::optional(std::array<unsigned, 4>{ 1, 1, 0, 0 }) && !ShaderText::FeatureVersion("1--1") &&
						 !ShaderText::FeatureVersion("1-2-3-4-5") && !ShaderText::FeatureVersion("") && !ShaderText::FeatureVersion("99999999999"));
		// Community Shaders' log: its success line; a failure naming the feature; its feature lines with none for it; nothing either way
		SHADERTEXT_CHECK(ShaderText::AddOnLoadedPerLog("[info] Loading Feature: 'LightLimitFix'\n[info] InverseSquareLighting.ini 1-0-0 successfully loaded\n") ==
						 std::optional<bool>(true));
		SHADERTEXT_CHECK(ShaderText::AddOnLoadedPerLog("[info] InverseSquareLighting.ini failed to load, feature disabled\n") == std::optional<bool>(false));
		SHADERTEXT_CHECK(ShaderText::AddOnLoadedPerLog("[info] InverseSquareLighting.ini failed to load, feature disabled\n", true) == std::optional<bool>(false));
		SHADERTEXT_CHECK(ShaderText::AddOnLoadedPerLog("[info] Loading Feature: 'LightLimitFix'\n[info] LightLimitFix.ini 1-0 successfully loaded\n") ==
						 std::optional<bool>(false));
		// the same lines in a log cut at its start settle nothing: the add-on's line may come later
		SHADERTEXT_CHECK(!ShaderText::AddOnLoadedPerLog("[info] Loading Feature: 'LightLimitFix'\n", true).has_value() &&
						 ShaderText::AddOnLoadedPerLog("[info] InverseSquareLighting.ini 1-1-0 successfully loaded\n", true) == std::optional<bool>(true));
		// a plain number behind a ! is its opposite, in brackets too; a name behind one, or more than the number, stays a maybe
		SHADERTEXT_CHECK(!Holds("#if !1\nInverseSquare\n#endif\n", kWord) && !Holds("#if !(1)\nInverseSquare\n#endif\n", kWord) &&
						 !Holds("#if (!1)\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if !0\nInverseSquare\n#else\ny\n#endif\n", kWord) && !Holds("#if !0\ny\n#else\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(Holds("#if !1 || defined(X)\nInverseSquare\n#endif\n", kWord) && Holds("#if (!1) || (1)\nInverseSquare\n#endif\n", kWord) &&
						 Holds("#if !VR\nInverseSquare\n#endif\n", kWord));
		// ... however many of them stand there
		SHADERTEXT_CHECK(!Holds("#if !!!1\nInverseSquare\n#endif\n", kWord) && Holds("#if !(!(1))\nInverseSquare\n#endif\n", kWord));
		SHADERTEXT_CHECK(!Holds("#if " + std::string(200000, '!') + "0\nInverseSquare\n#endif\n", kWord));
		// a macro's own parameter is none of its names; the name in its body is
		SHADERTEXT_CHECK(!Holds("#define TEST(InverseSquare) InverseSquare\nfloat a = TEST(1);\n", kWord) &&
						 !Holds("#define TEST(a, InverseSquare) (a * InverseSquare)\n", kWord));
		SHADERTEXT_CHECK(Holds("#define TEST(flags) (flags & LightFlags::InverseSquare)\n", kWord) && Holds("#define TEST LightFlags::InverseSquare\n", kWord));
		// the log's own refusal of a feature, and only that
		SHADERTEXT_CHECK(ShaderText::RefusedPerLog("[warn] LightLimitFix 0-0-0 is too old, major version incompatibility detected\n", "LightLimitFix") &&
						 ShaderText::RefusedPerLog("[info] LightLimitFix.ini failed to load, feature disabled\n", "LightLimitFix"));
		SHADERTEXT_CHECK(ShaderText::RefusedPerLog("[warn] The LightLimitFix.ini file is missing. This feature is not installed!\n", "LightLimitFix"));
		SHADERTEXT_CHECK(!ShaderText::RefusedPerLog("[info] LightLimitFix.ini 3-0-0 successfully loaded\n", "LightLimitFix") &&
						 !ShaderText::RefusedPerLog("[info] Loading Feature: 'LightLimitFix'\n", "LightLimitFix"));
		SHADERTEXT_CHECK(!ShaderText::RefusedPerLog("[warn] InverseSquareLighting 1-0-0 is too old\n", "LightLimitFix") && !ShaderText::RefusedPerLog("", "LightLimitFix"));
		// a longer name is another feature, on either side, refused or loaded; the name itself still counts behind it
		SHADERTEXT_CHECK(!ShaderText::RefusedPerLog("[info] LightLimitFixFoo.ini failed to load\n[warn] MyLightLimitFix 0-0-0 is too old\n", "LightLimitFix"));
		SHADERTEXT_CHECK(ShaderText::RefusedPerLog("[info] LightLimitFixFoo.ini 1-0-0 successfully loaded\n[info] LightLimitFixFoo: LightLimitFix.ini failed to load\n", "LightLimitFix"));
		SHADERTEXT_CHECK(!ShaderText::AddOnLoadedPerLog("[info] MyInverseSquareLighting.ini 1-1-0 successfully loaded\n").has_value());
		// another feature's own line
		SHADERTEXT_CHECK(ShaderText::AddOnLoadedPerLog("[info] LightLimitFix.ini 3-0-0 successfully loaded\n", false, "LightLimitFix") == std::optional<bool>(true) &&
						 ShaderText::AddOnLoadedPerLog("[info] InverseSquareLighting.ini 1-1-0 successfully loaded\n", false, "LightLimitFix") != std::optional<bool>(true));
		SHADERTEXT_CHECK(!ShaderText::AddOnLoadedPerLog("").has_value() && !ShaderText::AddOnLoadedPerLog("[warn] something else\n").has_value());
	}

#undef SHADERTEXT_CHECK
}
