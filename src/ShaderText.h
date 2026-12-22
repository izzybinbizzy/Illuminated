// What a shader file's code holds, read the way the shader compiler reads it (master: Tools\Shared Plugin Code, every copy kept equal
// by shared code sync.py), and Community Shaders' own word on loading its add-on. Game-free: ShaderTextChecks.h runs it off the game.
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ShaderText
{
	namespace Detail
	{
		[[nodiscard]] inline bool Ident(char a_c) noexcept { return std::isalnum(static_cast<unsigned char>(a_c)) != 0 || a_c == '_'; }

		[[nodiscard]] inline std::string_view TrimFront(std::string_view a_s) noexcept
		{
			while (!a_s.empty() && std::isspace(static_cast<unsigned char>(a_s.front()))) {
				a_s.remove_prefix(1);
			}
			return a_s;
		}

		enum class Cond
		{
			kFalse,  // a plain 0: the compiler leaves the branch out
			kTrue,   // a plain nonzero number: the branch is in, and every later branch of the block out
			kMaybe   // anything else (a name, defined(), 0 || 1): the branch may be in, so its code counts
		};

		// the body of a macro with its own parameters blanked: what the caller hands in is none of the macro's names
		[[nodiscard]] inline std::string WithoutParameters(std::string_view a_body, std::string_view a_parameters)
		{
			std::string out(a_body);
			for (std::size_t at = 0; at < a_parameters.size();) {
				if (!Ident(a_parameters[at])) {
					++at;
					continue;
				}
				std::size_t end = at;
				while (end < a_parameters.size() && Ident(a_parameters[end])) {
					++end;
				}
				const auto name = a_parameters.substr(at, end - at);
				for (auto hit = out.find(name); hit != std::string::npos; hit = out.find(name, hit + name.size())) {
					if ((hit == 0 || !Ident(out[hit - 1])) && (hit + name.size() == out.size() || !Ident(out[hit + name.size()]))) {
						std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(hit), name.size(), ' ');
					}
				}
				at = end;
			}
			return out;
		}

		[[nodiscard]] inline Cond Judge(std::string_view a_expr) noexcept
		{
			// a number in brackets is the number: "#if (0)" and "#if ((0))" leave their branch out as "#if 0" does; a plain number behind a ! is
			// its opposite ("#if !1", "#if !(0)"). Both are taken off the front, and as many closing brackets off the back, in one pass;
			// "(0) || (1)" and "(!1) || (1)" keep the brackets between, and are no plain number below
			std::size_t opened = 0, closed = 0;
			bool        opposite = false;
			while (!a_expr.empty() && (a_expr.front() == '(' || a_expr.front() == '!' || std::isspace(static_cast<unsigned char>(a_expr.front())))) {
				opened += a_expr.front() == '(' ? 1u : 0u;
				opposite = opposite != (a_expr.front() == '!');
				a_expr.remove_prefix(1);
			}
			while (!a_expr.empty() && (a_expr.back() == ')' || std::isspace(static_cast<unsigned char>(a_expr.back())))) {
				closed += a_expr.back() == ')' ? 1u : 0u;
				a_expr.remove_suffix(1);
			}
			if (opened != closed || a_expr.empty()) {
				return Cond::kMaybe;
			}
			// a plain number as the compiler takes one: decimal or 0x hexadecimal, with an optional u / l suffix
			while (!a_expr.empty() && (a_expr.back() == 'u' || a_expr.back() == 'U' || a_expr.back() == 'l' || a_expr.back() == 'L')) {
				a_expr.remove_suffix(1);
			}
			const bool hex = a_expr.size() > 2 && a_expr[0] == '0' && (a_expr[1] == 'x' || a_expr[1] == 'X');
			const auto digits = hex ? a_expr.substr(2) : a_expr;
			if (digits.empty()) {
				return Cond::kMaybe;
			}
			for (const char c : digits) {
				if (hex ? std::isxdigit(static_cast<unsigned char>(c)) == 0 : (c < '0' || c > '9')) {
					return Cond::kMaybe;
				}
			}
			return (digits.find_first_not_of('0') == std::string_view::npos) != opposite ? Cond::kFalse : Cond::kTrue;
		}

		struct Frame
		{
			bool parent{ true };    // the block itself stands in code that counts
			bool active{ true };    // the branch now open counts
			bool anyTrue{ false };  // a branch of this block was a plain nonzero number: every later one is out
		};
	}

	// the code of a shader text, read in the compiler's order: every line end (LF, CRLF or a lone CR, as the compiler's lexer takes
	// them) made one LF and a line ending in a backslash joined to the next first, then comments left out (// to the line's end, /* */;
	// a quoted literal opens none, and its contents are blanked: a word inside quotes is no identifier), then every branch of a #if / #elif / #else block the compiler
	// surely leaves out (a plain 0, or a branch after a plain nonzero one) taken out, nested blocks inside such a branch with it. Each
	// step is one pass over the text: a file of many blocks costs no more than its length
	[[nodiscard]] inline std::string Code(std::string_view a_text)
	{
		// a UTF-8 byte order mark at the start is no part of the code (the shader compiler skips it too)
		if (a_text.starts_with("\xEF\xBB\xBF")) {
			a_text.remove_prefix(3);
		}
		std::string joined;
		joined.reserve(a_text.size());
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const char c = a_text[i];
			if (c == '\\' && a_text.substr(i + 1, 2) == "\r\n") {
				i += 2;
			} else if (c == '\\' && (a_text.substr(i + 1, 1) == "\n" || a_text.substr(i + 1, 1) == "\r")) {
				++i;
			} else if (c == '\r') {
				if (a_text.substr(i + 1, 1) != "\n") {
					joined.push_back('\n');
				}
			} else {
				joined.push_back(c);
			}
		}
		const std::string_view text(joined);
		std::string            plain;
		plain.reserve(text.size());
		for (std::size_t i = 0; i < text.size(); ++i) {
			const char c = text[i];
			if (c == '"' || c == '\'') {
				// a quoted literal keeps its quotes and blanks its contents (its escapes with them): it opens no comment and names no
				// identifier; it ends at its closing quote or the line's end
				std::size_t j = i + 1;
				while (j < text.size() && text[j] != c && text[j] != '\n') {
					j += text[j] == '\\' && j + 1 < text.size() && text[j + 1] != '\n' ? 2 : 1;
				}
				const bool closed = j < text.size() && text[j] == c;
				plain.push_back(c);
				plain.append(j - i - 1, ' ');
				if (closed) {
					plain.push_back(c);
				}
				i = closed ? j : j - 1;
			} else if (text.substr(i, 2) == "//") {
				i = text.find('\n', i);
				if (i == std::string_view::npos) {
					break;
				}
				plain.push_back('\n');
			} else if (text.substr(i, 2) == "/*") {
				const auto end = text.find("*/", i + 2);
				if (end == std::string_view::npos) {
					break;
				}
				i = end + 1;
				plain.push_back(' ');
			} else {
				plain.push_back(c);
			}
		}
		std::vector<Detail::Frame> frames;
		std::string                kept;
		kept.reserve(plain.size());
		std::size_t start = 0;
		for (;;) {
			auto       end = plain.find('\n', start);
			const bool last = end == std::string::npos;
			if (last) {
				end = plain.size();
			}
			const std::string_view line(plain.data() + start, end - start);
			bool                   live = frames.empty() || frames.back().active;
			auto                   d = Detail::TrimFront(line);
			if (d.starts_with('#')) {
				d = Detail::TrimFront(d.substr(1));
				const auto word = [&d](std::string_view a_word) { return d.starts_with(a_word) && (d.size() == a_word.size() || !Detail::Ident(d[a_word.size()])); };
				if (word("ifdef") || word("ifndef")) {
					frames.push_back({ live, live, false });
					live = false;
				} else if (word("if")) {
					const auto c = Detail::Judge(d.substr(2));
					frames.push_back({ live, live && c != Detail::Cond::kFalse, c == Detail::Cond::kTrue });
					live = false;
				} else if (word("elif") && !frames.empty()) {
					auto&      f = frames.back();
					const auto c = Detail::Judge(d.substr(4));
					f.active = f.parent && !f.anyTrue && c != Detail::Cond::kFalse;
					f.anyTrue = f.anyTrue || c == Detail::Cond::kTrue;
					live = false;
				} else if (word("else") && !frames.empty()) {
					auto& f = frames.back();
					f.active = f.parent && !f.anyTrue;
					f.anyTrue = true;
					live = false;
				} else if (word("endif") && !frames.empty()) {
					frames.pop_back();
					live = false;
				} else if (word("include")) {
					// a header's name (<...> or "...") is a file, never an identifier of the code; the directive itself stays as a bare
					// "#include", so HasCode counts what the compiler pulls in - in a branch the compiler keeps only
					if (live) {
						kept.append("#include");
					}
					live = false;
				} else if (word("define")) {
					// a macro's name is no use of it: "#define InverseSquare 0" names nothing the shader does. Only what it stands for is
					// code (a macro whose body tests LightFlags::InverseSquare still counts where it is kept)
					if (live) {
						auto        body = Detail::TrimFront(d.substr(6));
						std::size_t n = 0;
						while (n < body.size() && Detail::Ident(body[n])) {
							++n;
						}
						body.remove_prefix(n);
						std::string_view parameters;
						if (!body.empty() && body.front() == '(') {
							const auto close = body.find(')');
							parameters = body.substr(1, close == std::string_view::npos ? std::string_view::npos : close - 1);
							body.remove_prefix(close == std::string_view::npos ? body.size() : close + 1);
						}
						// still a directive line (HasCode counts no #define as code): only the name is gone from it
						kept.append("#define ");
						kept.append(Detail::WithoutParameters(body, parameters));
					}
					live = false;
				} else if (word("undef")) {
					// a macro taken away names no code: "#undef InverseSquare" is no sign the shader uses it
					live = false;
				}
			}
			if (live) {
				kept.append(line);
			}
			kept.push_back('\n');
			if (last) {
				break;
			}
			start = end + 1;
		}
		return kept;
	}

	// whether a shader holds code the compiler would build: a line of code, or an active #include of another file (whose contents it
	// pulls in); a file of only comments, left-out branches, include guards (#ifndef / #define / #endif) or #undef holds none
	[[nodiscard]] inline bool HasCode(std::string_view a_text)
	{
		const auto  code = Code(a_text);
		std::size_t start = 0;
		while (start <= code.size()) {
			const auto end = code.find('\n', start);
			const auto line = Detail::TrimFront(std::string_view(code).substr(start, end == std::string::npos ? std::string::npos : end - start));
			if (!line.empty() && line.find_first_not_of(" \t\r\f\v") != std::string_view::npos) {
				constexpr std::string_view kInclude = "#include";
				// the directive itself, never a longer word that starts with it
				if (line.front() != '#' || (line.starts_with(kInclude) && (line.size() == kInclude.size() || !Detail::Ident(line[kInclude.size()])))) {
					return true;
				}
			}
			if (end == std::string::npos) {
				break;
			}
			start = end + 1;
		}
		return false;
	}

	// whether a shader's CODE names a_word as a whole identifier: "NotInverseSquare" or "InverseSquareOff" holds the letters and is
	// another name, a note in a comment is no code, and a branch the compiler leaves out holds nothing
	[[nodiscard]] inline bool Holds(std::string_view a_text, std::string_view a_word)
	{
		if (a_word.empty()) {
			return false;
		}
		const auto code = Code(a_text);
		for (auto at = code.find(a_word); at != std::string::npos; at = code.find(a_word, at + 1)) {
			const bool before = at > 0 && Detail::Ident(code[at - 1]);
			const bool after = at + a_word.size() < code.size() && Detail::Ident(code[at + a_word.size()]);
			if (!before && !after) {
				return true;
			}
		}
		return false;
	}

	// the version Community Shaders 1.4.6 ships its inverse-square add-on at: the oldest it loads (its FEATURE_MINIMAL_VERSIONS)
	inline constexpr std::array<unsigned, 4> kAddOnMinimal{ 1, 1, 0, 0 };

	// a feature version as Community Shaders reads it ("1-1-0", dashes or dots, up to four whole numbers); nothing when it is no
	// such number, which it refuses
	[[nodiscard]] inline std::optional<std::array<unsigned, 4>> FeatureVersion(std::string_view a_text)
	{
		std::array<unsigned, 4> out{};
		std::size_t             part = 0;
		bool                    digit = false;
		for (const char c : a_text) {
			if (c >= '0' && c <= '9') {
				if (out[part] > 99999) {
					return std::nullopt;
				}
				out[part] = out[part] * 10 + static_cast<unsigned>(c - '0');
				digit = true;
			} else if ((c == '-' || c == '.') && digit && part + 1 < out.size()) {
				++part;
				digit = false;
			} else {
				return std::nullopt;
			}
		}
		return digit ? std::optional(out) : std::nullopt;
	}

	// Community Shaders 1.4.6 loads a feature only when its .ini in Shaders\Features names its version under [Info], one it can read
	// and no older than the one it ships (Feature::Load, read in its source): whether this text does, any case, as its ini reader
	// (SimpleIni, one value a key) takes it - a Version given twice, in one [Info] or two, is the last one
	[[nodiscard]] inline bool FeatureIniLoads(std::string_view a_text, const std::array<unsigned, 4>& a_minimal = kAddOnMinimal)
	{
		const auto trim = [](std::string_view a_s) {
			const auto first = a_s.find_first_not_of(" \t\r\f\v");
			if (first == std::string_view::npos) {
				return std::string_view{};
			}
			return a_s.substr(first, a_s.find_last_not_of(" \t\r\f\v") - first + 1);
		};
		const auto same = [](std::string_view a_a, std::string_view a_b) {
			return a_a.size() == a_b.size() && std::equal(a_a.begin(), a_a.end(), a_b.begin(), [](char a_x, char a_y) {
				return std::tolower(static_cast<unsigned char>(a_x)) == std::tolower(static_cast<unsigned char>(a_y));
			});
		};
		if (a_text.starts_with("\xEF\xBB\xBF")) {
			a_text.remove_prefix(3);
		}
		bool                            info = false;
		std::optional<std::string_view> last;
		std::size_t                     start = 0;
		while (start <= a_text.size()) {
			const auto end = a_text.find_first_of("\r\n", start);  // CR alone ends a line too, as SimpleIni reads it; CR LF gives an empty one
			const auto line = trim(a_text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
			if (!line.empty() && line.front() == '[') {
				const auto close = line.find(']');
				info = close != std::string_view::npos && same(trim(line.substr(1, close - 1)), "Info");
			} else if (info && !line.empty() && line.front() != ';' && line.front() != '#') {
				const auto equals = line.find('=');
				if (equals != std::string_view::npos && same(trim(line.substr(0, equals)), "Version")) {
					last = trim(line.substr(equals + 1));
				}
			}
			if (end == std::string_view::npos) {
				break;
			}
			start = end + 1;
		}
		// the last Version is the one read: a version it cannot read, or an older one, does not load
		const auto version = last ? FeatureVersion(*last) : std::nullopt;
		return version && *version >= a_minimal;
	}

	// what a log line says after the feature's name, the name standing alone ("MyLightLimitFix" and "LightLimitFixFoo" are other features)
	[[nodiscard]] inline std::optional<std::string_view> AfterName(std::string_view a_line, std::string_view a_feature)
	{
		for (auto at = a_line.find(a_feature); at != std::string_view::npos; at = a_line.find(a_feature, at + 1)) {
			const auto rest = a_line.substr(at + a_feature.size());
			if ((at == 0 || !Detail::Ident(a_line[at - 1])) && (rest.empty() || !Detail::Ident(rest.front()))) {
				return rest;
			}
		}
		return std::nullopt;
	}

	// whether the shader mod's log says in so many words that it did not load this feature (its file missing, too old, unknown to it or
	// obsolete). Only a line of that kind counts: each shader mod words the rest of its log its own way
	[[nodiscard]] inline bool RefusedPerLog(std::string_view a_log, std::string_view a_feature)
	{
		bool refused = false;
		for (std::size_t start = 0; start <= a_log.size();) {
			const auto end = a_log.find('\n', start);
			const auto line = a_log.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			if (const auto rest = AfterName(line, a_feature)) {
				if (line.find("successfully loaded") != std::string_view::npos) {
					return false;
				}
				for (const std::string_view why : { ".ini failed to load", " is too old", " is an old feature version", " is an unknown feature", " has invalid version format",
						 ".ini file is missing", " is an obsolete feature" }) {
					refused = refused || rest->find(why) != std::string_view::npos;
				}
			}
			if (end == std::string_view::npos) {
				break;
			}
			start = end + 1;
		}
		return refused;
	}

	// Community Shaders' own word on its inverse-square add-on this session, from its log: it loads its features at its own plugin
	// load, before any data load, a line each. True: "InverseSquareLighting.ini <version> successfully loaded". False: a line naming
	// the feature without that (its file missing, too old, obsolete), or its feature lines with none for it (switched off at boot,
	// by the player's settings or an override file). Nothing: the log says neither (not there, or kept at another level), or a_cut: only
	// its start was read, and the feature's line may stand past it
	[[nodiscard]] inline std::optional<bool> AddOnLoadedPerLog(std::string_view a_log, bool a_cut = false, std::string_view a_feature = "InverseSquareLighting")
	{
		bool        named = false, features = false;
		std::size_t start = 0;
		while (start <= a_log.size()) {
			const auto end = a_log.find('\n', start);
			const auto line = a_log.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			const auto rest = AfterName(line, a_feature);
			if (rest && rest->starts_with(".ini") && line.find("successfully loaded") != std::string_view::npos) {
				return true;
			}
			named = named || rest.has_value();
			features = features || line.find("Loading Feature") != std::string_view::npos;
			if (end == std::string_view::npos) {
				break;
			}
			start = end + 1;
		}
		return ((named || features) && !a_cut) || RefusedPerLog(a_log, a_feature) ? std::optional<bool>(false) : std::nullopt;
	}
}
