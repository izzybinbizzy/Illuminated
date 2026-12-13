// Shared by our plugins (the master: Tools\Shared Plugin Code\NoteRingChecks.h): NoteRing's off-game checks
// GPL-3.0-or-later; see each plugin's LICENSE.txt.

#pragma once

#include "NoteRing.h"

#include <atomic>
#include <cstdint>
#include <set>
#include <thread>
#include <vector>

namespace NoteRingChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	inline constexpr int kCount = 18;

#define NOTERING_CHECK(x) a_check((x), #x, __LINE__)

	inline void Run(Check a_check)
	{
		// nothing noted: the drain reads no slot and reports no loss
		{
			NoteRing<8> ring;
			int         taken = 0;
			NOTERING_CHECK(!ring.Armed());
			NOTERING_CHECK(!ring.Drain([&](std::uint64_t) { ++taken; }) && taken == 0);
		}
		// notes come out once each; a second drain finds nothing; the empty note is never written
		{
			NoteRing<8>             ring;
			std::set<std::uint64_t> got;
			ring.Note(0);
			NOTERING_CHECK(!ring.Armed());
			ring.Note(5);
			ring.Note(7);
			NOTERING_CHECK(ring.Armed());
			const bool                    lost = ring.Drain([&](std::uint64_t a_note) { got.insert(a_note); });
			const std::set<std::uint64_t> want{ 5, 7 };
			NOTERING_CHECK(!lost && got == want);
			int again = 0;
			NOTERING_CHECK(!ring.Drain([&](std::uint64_t) { ++again; }) && again == 0 && !ring.Armed());
		}
		// a full ring takes every note; one more than it holds reports the loss once, and the next drain is clean
		{
			NoteRing<4> ring;
			int         taken = 0;
			for (std::uint64_t i = 1; i <= 4; ++i) {
				ring.Note(i);
			}
			NOTERING_CHECK(!ring.Drain([&](std::uint64_t) { ++taken; }) && taken == 4);
			taken = 0;
			for (std::uint64_t i = 1; i <= 5; ++i) {
				ring.Note(i);
			}
			NOTERING_CHECK(ring.Drain([&](std::uint64_t) { ++taken; }) && taken == 4);
			ring.Note(9);
			taken = 0;
			NOTERING_CHECK(!ring.Drain([&](std::uint64_t) { ++taken; }) && taken == 1);
		}
		// four threads note at once, the reader drains beside them: every note is taken once, or its loss is reported
		{
			NoteRing<1024>           ring;
			std::vector<std::thread> writers;
			for (std::uint64_t t = 0; t < 4; ++t) {
				writers.emplace_back([&ring, t]() {
					for (std::uint64_t i = 1; i <= 200; ++i) {
						ring.Note(t * 1000 + i);
					}
				});
			}
			std::multiset<std::uint64_t> got;
			bool                         lost = false;
			for (int pass = 0; pass < 50; ++pass) {
				lost = ring.Drain([&](std::uint64_t a_note) { got.insert(a_note); }) || lost;
			}
			for (auto& w : writers) {
				w.join();
			}
			lost = ring.Drain([&](std::uint64_t a_note) { got.insert(a_note); }) || lost;
			bool once = true;
			for (const auto note : got) {
				once = once && got.count(note) == 1;
			}
			NOTERING_CHECK(once);
			NOTERING_CHECK(lost || got.size() == 800);
			NOTERING_CHECK(!lost);
		}
		// the same with a ring far too small, so slots are reused while the reader drains: still no note twice, and every note
		// that did not come out is reported as lost
		{
			NoteRing<16>             ring;
			std::vector<std::thread> writers;
			// the writers start only once the reader is ready, and the reader drains while any of them still writes
			std::atomic<bool> go{ false };
			std::atomic<int>  writing{ 4 };
			for (std::uint64_t t = 0; t < 4; ++t) {
				writers.emplace_back([&ring, &go, &writing, t]() {
					while (!go.load()) {
						std::this_thread::yield();
					}
					for (std::uint64_t i = 1; i <= 200; ++i) {
						ring.Note(t * 1000 + i);
					}
					writing.fetch_sub(1);
				});
			}
			std::multiset<std::uint64_t> got;
			bool                         lost = false;
			go.store(true);
			for (int pass = 0; pass < 50 || writing.load() > 0; ++pass) {
				lost = ring.Drain([&](std::uint64_t a_note) { got.insert(a_note); }) || lost;
			}
			for (auto& w : writers) {
				w.join();
			}
			lost = ring.Drain([&](std::uint64_t a_note) { got.insert(a_note); }) || lost;
			bool once = true;
			for (const auto note : got) {
				once = once && got.count(note) == 1;
			}
			NOTERING_CHECK(once && got.size() <= 800);
			NOTERING_CHECK(got.size() == 800 || lost);
		}
		// an overwrite during a drain, step by step: the reader stops in its first note while a writer wraps round onto a slot it has
		// not reached yet; that slot gives the newer note, the overwrite is told once, and the note written behind the reader comes
		// with the next drain
		{
			NoteRing<4>                ring;
			std::vector<std::uint64_t> first, second;
			ring.Note(1);
			ring.Note(2);
			const bool lost = ring.Drain([&](std::uint64_t a_note) {
				if (first.empty()) {
					for (std::uint64_t n = 3; n <= 6; ++n) {
						ring.Note(n);  // 3 and 4 into the empty slots, 5 behind the reader, 6 over the unread 2
					}
				}
				first.push_back(a_note);
			});
			const bool lostAgain = ring.Drain([&](std::uint64_t a_note) { second.push_back(a_note); });
			NOTERING_CHECK((lost && first == std::vector<std::uint64_t>{ 1, 6, 3, 4 }));
			NOTERING_CHECK((!lostAgain && second == std::vector<std::uint64_t>{ 5 }));
		}
		// a taker that throws on one note: that note is told as lost, the drain goes on to the next, and nothing is left behind
		{
			NoteRing<4>                ring;
			std::vector<std::uint64_t> got;
			ring.Note(1);
			ring.Note(2);
			const bool                 lost = ring.Drain([&](std::uint64_t a_note) {
				if (a_note == 1) {
					throw 1;
				}
				got.push_back(a_note);
			});
			std::vector<std::uint64_t> after;
			const bool                 lostAgain = ring.Drain([&](std::uint64_t a_note) { after.push_back(a_note); });
			NOTERING_CHECK((lost && got == std::vector<std::uint64_t>{ 2 }));
			NOTERING_CHECK((!lostAgain && after.empty()));
		}
	}

#undef NOTERING_CHECK
}
