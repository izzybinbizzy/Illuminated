// Glow::Scaled - the light scaler Illuminated, RELight - Spell Lighting NG and Crossfire share (one master copy here; FadeGlow.h
// includes it, Crossfire includes it straight)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Plain numbers, no game types: tests/test_fade.cpp (Illuminated, RELight) and tests/test_heat.cpp (Crossfire) run it on any compiler.

#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace Glow
{
	// A scaler that multiplies a value some other code sets (Light Placer rewrites a flickering light's fade every
	// frame, and leaves a steady one alone). Whatever the value holds that we did not write is the new base; we write
	// base * factor. Calling it twice in one frame writes the same number: it never compounds with itself.
	//
	// It CAN compound with another plugin that scales the same value the same way: each sees the other's write as a new
	// base, so the base shrinks (or grows) by the same ratio every frame, toward black or white. Over a few dozen frames a
	// light's own smooth animation (a fade-in, a slow pulse) looks just like that, so a look at the numbers alone cannot
	// tell them apart. Cause and effect can: while a loop is suspected, what we write carries a tiny random dither
	// (0.5%, far below what the eye sees). In a loop, what we read back next frame is our own write times the other
	// plugin's factor, so it follows our write exactly; a value the owner wrote pays no attention to it. So:
	//   - a base that moves by one steady ratio for 30 frames starts a probe, which needs 24 frames where the read-back
	//     followed our dither (a vote comes only on a frame where the dither changed sign: about 48 frames, under 1 s at
	//     60 fps);
	//   - the probe finds the loop: the base is frozen at its value before the drift, and the dither goes on, checking
	//     every frame; the moment the read-back stops following our writes (the loop ended, or it was never one), the
	//     freeze ends and the value read is the base again;
	//   - the probe finds the owner's own animation: nothing is frozen, and no probe runs again for kCooldownFrames reads the owner
	//     changed (3 seconds at 60 fps of a light rewritten every frame; a light left unchanged waits longer).
	// Values may be negative (a darkness light's fade).
	struct Scaled
	{
		enum class Watch : std::uint8_t
		{
			kFollow,  // the usual case: the value read is the base
			kProbe,   // a loop is suspected: dithering, still following
			kFrozen   // a loop: the base is held, and dithering still checks it
		};

		float base{ 0.0f };
		float written{ 0.0f };  // what we wrote last (meaningful once `touched`)
		bool  touched{ false };
		Watch watch{ Watch::kFollow };
		bool  frozen{ false };  // watch == kFrozen, kept as a plain flag for the menu and the tests

		static constexpr int   kDriftFrames = 30;
		static constexpr int   kProbeFrames = 24;
		static constexpr int   kCooldownFrames = 180;
		static constexpr float kDither = 0.005f;     // half a percent, at frame rate: far below what the eye sees
		static constexpr float kMoving = 0.0005f;    // a read moved by more than this counts toward a drift
		static constexpr float kBandSlack = 0.003f;  // a loop sample may sit this far outside the band its loop has shown so far
		static constexpr float kCreep = 0.01f;       // a run of smaller steady steps that lost (or gained) this much in all is a drift too
		static constexpr int   kCollapseFrames = 3;  // a drift this long that already lost all but kCollapse of the value is held
		static constexpr float kCollapse = 1e-6f;
		static constexpr int   kQuietReads = 8;    // held, this many reads of only our own write: the loop is over
		static constexpr int   kFarVotes = 4;      // of the last 24 votes, this many far ones show an owner (a loop strays on 0.6 %)
		static constexpr int   kMostVotes = 96;    // a probe still undecided after this many votes lets go
		static constexpr int   kLoopVotes = 24;    // of the probe's last 24 votes, this many show a loop's read-back: all of them
		static constexpr float kLoopExact = 0.5f;  // how near a loop vote's step sits to 0 or -1 times our own (a share of it)

		// a_frame: the caller's frame number, when one scaler may be called several times a frame (one per material, met once per
		// mesh); 0 = none known, every read counts
		[[nodiscard]] float Apply(float a_current, float a_factor, std::uint32_t a_frame = 0) noexcept
		{
			// a value that is no number is never taken as a base: our last write stands (none yet: left as it is)
			if (!std::isfinite(a_current)) {
				return touched ? written : a_current;
			}
			if (!touched) {
				base = a_current;
			} else if (a_current != written) {
				quiet = 0;
				quietFrame = a_frame;  // the repeats of this frame read our new write: they are not quiet frames
				NewRead(a_current);
			} else if (watch != Watch::kFollow && (a_frame == 0 || a_frame != quietFrame)) {
				// a loop writes every frame: frames that only give our own write back mean it ended. A probe keeps the base it followed;
				// a hold takes the last value read only when it was the owner's one steady write, never a last loop sample (its ratio
				// to our write was the loop's own); a collapse hold the votes never confirmed keeps the value it held. What the numbers
				// cannot tell apart: an owner's one write that lands inside the loop's band and then stops reads as the loop's last
				// sample, so the held base stays until the owner writes again
				quietFrame = a_frame;
				if (++quiet >= kQuietReads) {
					if (watch == Watch::kProbe) {
						Leave(base);
					} else {
						Leave(lastFeedback ? base : follow);
					}
				}
			}
			const float dither = watch == Watch::kFollow ? 1.0f : 1.0f + kDither * sign;
			const float v = base * a_factor * dither;
			// a product past the float range is never written: the last write stands (none yet: the light keeps its own value)
			if (!std::isfinite(v)) {
				return touched ? written : a_current;
			}
			written = v;
			writtenFactor = a_factor;
			touched = true;
			return v;
		}

		// the base Apply would go on to use if it were given a_current now, in every watch state (ReachCutoffFactor needs it before the write).
		// a_frame: the frame number the Apply that follows is given, so a read it would not count is not counted here either
		[[nodiscard]] float BaseFor(float a_current, std::uint32_t a_frame = 0) const noexcept
		{
			Scaled next = *this;
			(void)next.Apply(a_current, 1.0f, a_frame);
			return next.base;
		}

		[[nodiscard]] bool Written() const noexcept { return touched; }

		// the owner's own value moved by a_ratio from outside (the Brightness slider): every base kept moves with it - the one in use,
		// a probe's base from before the drift, a collapse hold's and the owner's last write a quiet end may adopt - so a later verdict
		// never gives back the old brightness
		void Rebase(float a_ratio) noexcept
		{
			// a base past the float range is never kept (Restore would hand it to the light): the next read takes the live value as the base
			if (!std::isfinite(base * a_ratio)) {
				Leave(base);
				touched = false;
				return;
			}
			base *= a_ratio;
			// an older base that cannot make the move has nothing left to say: the one in use stands for it
			const auto kept = [this, a_ratio](float& a_base) {
				a_base *= a_ratio;
				if (!std::isfinite(a_base)) {
					a_base = base;
					return false;
				}
				return true;
			};
			if (!kept(driftFrom)) {
				drift = 0;
			}
			(void)kept(restoreTo);
			(void)kept(follow);
			if (newRatioWrite *= a_ratio; !std::isfinite(newRatioWrite)) {
				haveNewRatio = false;
			}
		}

		// what to put back when we let go: our base if the value still holds our write, else leave it. Held, with the owner's own write read
		// last (no loop sample): that write, as a quiet end would take it
		[[nodiscard]] float Restore(float a_current) const noexcept
		{
			if (!touched || a_current != written) {
				return a_current;
			}
			return watch == Watch::kFrozen && !lastFeedback ? follow : base;
		}

		// the dither's signs from this seed instead of the scaler's own address (the tests run many seeds; the game's lights each
		// keep their address's)
		void Seed(std::uint32_t a_seed) noexcept
		{
			rng = a_seed | 1u;
			seeded = true;
		}

	private:
		// someone else wrote the value since our last write (usually once a frame; twice if its owner writes it in two passes, which only makes the probe decide sooner)
		void NewRead(float a_current) noexcept
		{
			// a loop multiplies our write: it never turns it off or flips its sign, so a zero or a flipped value read back is the
			// owner's own, and a held base is let go at once (the log vote below cannot weigh it)
			if (watch != Watch::kFollow && (a_current == 0.0f || written == 0.0f || (a_current > 0.0f) != (written > 0.0f))) {
				Leave(a_current);
				return;
			}
			if (watch != Watch::kFollow) {
				Vote(a_current);
				prevSign = sign;
				sign = NextSign();
			}
			if (watch != Watch::kFollow) {
				// a loop sample comes back as our write times the other scaler's factor, inside the band of ratios the loop has shown
				// (its own dither moves it a little); an owner's write keeps no ratio to ours. The band is learnt while probing and
				// while held, from in-band reads only, so one owner write that happens to sit near it does not widen it
				const float r = a_current / written;
				const bool  inBand = haveLoopRatio && r >= loopLo * (1.0f - kBandSlack) && r <= loopHi * (1.0f + kBandSlack);
				if (watch == Watch::kProbe || inBand || !haveLoopRatio) {
					loopLo = haveLoopRatio ? (std::min)(loopLo, r) : r;
					loopHi = haveLoopRatio ? (std::max)(loopHi, r) : r;
					haveLoopRatio = true;
				}
				// a loop that changed its factor and goes on: once a full run of votes shows the read-back following our writes
				// again, its new ratio is the loop's - learnt, so a quiet end keeps the held base, never a feedback sample
				// a new ratio counts only after a full run of votes taken since it first showed, each read keeping it: one owner write
				// that sits out of the band (then silence) never becomes the loop's
				if (watch == Watch::kFrozen && !inBand && haveLoopRatio) {
					if (!haveNewRatio || std::abs(r - newRatio) > kBandSlack * std::abs(newRatio)) {
						newRatio = r;
						newRatioVotes = votes;
						haveNewRatio = true;
						newRatioWrite = written;
						newRatioFollows = false;
					} else if (votes - newRatioVotes >= kLoopVotes && LoopShown()) {
						loopLo = loopHi = r;
						haveNewRatio = false;
					}
				} else if (inBand) {
					haveNewRatio = false;
				}
				// a new ratio kept while our own write moved by more than the ratio may stray follows it already: the loop's, though its run is not
				// full yet (an owner's steady value keeps no ratio to a write that moved; the dither's two signs lie a whole percent apart)
				if (haveNewRatio) {
					newRatioFollows = newRatioFollows || std::abs(written - newRatioWrite) > kDither * std::abs(newRatioWrite);
				}
				lastFeedback = watch == Watch::kFrozen && (inBand || (loopLo == r && loopHi == r) || (haveNewRatio && newRatioFollows));
			}
			follow = a_current;  // what came back this time, for the next frozen vote
			switch (watch) {
			case Watch::kFollow:
				{
					cooldown = cooldown > 0 ? cooldown - 1 : 0;
					const float ratio = base != 0.0f ? a_current / base : 1.0f;
					// a weak loop moves the value by well under a percent a read (two scalers at 0.999: 0.2 %) and still drains it
					const bool moving = std::abs(ratio - 1.0f) > kMoving;
					// a loop's ratio is the same to the last digit frame after frame; a smooth animation's creeps. A step too small to
					// count as moving (two scalers at 0.9998) still runs, and its run is judged by what it lost in all
					const bool changed = ratio != 1.0f;
					// a loop's ratio to OUR WRITE is its own factor, steady even while our factor moves (a base ratio then moves with it)
					const float toWrite = written != 0.0f ? a_current / written : 1.0f;
					const bool  loopy = toWrite != 1.0f && std::abs(toWrite - lastToWrite) < 0.002f * std::abs(lastToWrite);
					lastToWrite = toWrite;
					const bool steady = changed && (std::abs(ratio - lastRatio) < 0.002f * std::abs(lastRatio) || loopy);
					if (!steady || drift == 0) {
						driftFrom = base;
					}
					drift = steady ? drift + 1 : (changed ? 1 : 0);
					lastRatio = ratio;
					base = a_current;
					const float left = driftFrom != 0.0f ? std::abs(a_current / driftFrom) : 1.0f;
					// a loop so strong it would wear the value down to nothing before the probe could vote (six decades lost in a few
					// reads) is held at once where it stands, cooldown or not, and given its base from before the drift only once the
					// votes show a loop: an owner's own fade that deep goes on as soon as its write is seen
					if (drift >= kCollapseFrames && (left < kCollapse || left > 1.0f / kCollapse)) {
						Enter(Watch::kProbe);
						Enter(Watch::kFrozen);
						restoreTo = driftFrom;
						restorePending = true;
						loopLo = loopHi = written != 0.0f ? a_current / written : 1.0f;  // the band starts at the read that showed the collapse
						haveLoopRatio = written != 0.0f;
					} else if (drift >= kDriftFrames && cooldown == 0 && (moving || std::abs(left - 1.0f) > kCreep)) {
						Enter(Watch::kProbe);
					}
					break;
				}
			case Watch::kProbe:
				base = a_current;
				if (OwnerSeen()) {
					Leave(a_current);  // the owner's own animation
				} else if (votes >= kProbeFrames) {
					// a loop never echoes our dither (measured: 0 echoes in 60,000 freezes); an owner's own fast fade echoes a few
					// times even when it is too quick to show it on most frames - it is let go, never pinned
					if (LoopShown()) {
						Enter(Watch::kFrozen);
						base = driftFrom;  // another scaler feeds our output back to us: keep the base from before the loop
					} else if (OwnerShown() || votes >= kMostVotes) {
						Leave(a_current);
					}
				}
				break;
			case Watch::kFrozen:
				// held, votes that land neither on an echo of our dither nor on the loop's place let go: an owner's own wave after the loop
				// gives them. What the votes cannot tell from it: a loop whose other scaler's factor jumps by more than the dither every frame
				// (0.8, 0.9, 0.8 ...) gives the same votes, and is let go too
				if (OwnerSeen() || OwnerShown()) {
					Leave(a_current);  // the read-back stopped following our writes: the value read is the owner's
				} else if (restorePending && votes >= kProbeFrames && LoopShown()) {
					base = restoreTo;  // a collapse hold the votes show is a loop: the base from before it comes back
					restorePending = false;
				}
				break;
			}
		}

		// One frame's vote. x = log(what came back / what we wrote). If the owner wrote it, x carries our dither inverted,
		// so its change from last frame is about -dither * (sign - previous sign); if another scaler multiplied our write,
		// x does not follow our signs at all (it is steady, or carries that scaler's own random dither). A vote counts only
		// on a frame our sign flipped.
		void Vote(float a_current) noexcept
		{
			if (written == 0.0f || a_current == 0.0f || (a_current > 0.0f) != (written > 0.0f)) {
				haveX = false;
				return;
			}
			// frozen, our write is the held base's: what comes back is measured against it moved as the owner's value moved since,
			// so an owner that keeps fading faster than the dither still echoes it and is let go (it never would otherwise)
			const float ref = watch == Watch::kFrozen && base != 0.0f && follow != 0.0f && (follow > 0.0f) == (base > 0.0f) ?
			                      written * (follow / base) :
			                      written;
			// our own factor taken back out: one that moves every frame (the fading module's) would otherwise read as the owner's
			// value not following our dither, and an owner's own fade could be held
			const bool factorOk = writtenFactor > 0.0f && std::isfinite(writtenFactor);
			// two looks: the raw ratio to our write itself for a loop (another scaler multiplies our write, whatever our factor or
			// the held base did), and against the owner's moved value with our factor taken out for the owner (whose value never carried it)
			const float raw = std::log(a_current / written);
			const float x = std::log(a_current / ref) + (factorOk ? std::log(writtenFactor) : 0.0f);
			if (haveX && sign != prevSign) {
				const float want = -kDither * (sign - prevSign);  // what the owner's value would show: +-2 dither
				const float d = x - lastX;
				const bool  echoed = std::abs(d - want) < 0.5f * std::abs(want);
				// a loop gives our write back times its factor: what came back kept its place against our write, or moved by exactly our
				// own step the other way (measured: 0 or -1 times want; a foreign factor that moves shifts both a little); our step echoed is the owner
				const float dRaw = raw - lastRaw;
				const bool  still = std::abs(dRaw) < kLoopExact * std::abs(want) || std::abs(dRaw + want) < kLoopExact * std::abs(want);
				// a read-back that kept the loop's place against our write is the loop's, whatever our own factor's step made the
				// factor-adjusted look do: only an echo the raw ratio did not keep is the owner's
				const bool echo = echoed && !still;
				ownerVotes = (ownerVotes << 1) | (echo ? 1u : 0u);
				loopVotes = (loopVotes << 1) | (still ? 1u : 0u);
				farVotes = (farVotes << 1) | (!still && !echo ? 1u : 0u);
				++votes;
			}
			lastX = x;
			lastRaw = raw;
			haveX = true;
		}

		// most of the last 8 votes saw our dither come back inverted: the value is the owner's, not a loop's
		[[nodiscard]] bool OwnerSeen() const noexcept { return votes >= 4 && std::popcount(ownerVotes & 0xFFu) >= (votes >= 8 ? 6 : 4); }

		// the last 24 votes show an owner: more than one echo, or votes that landed neither on our echo nor on a loop's place
		[[nodiscard]] bool OwnerShown() const noexcept
		{
			return std::popcount(ownerVotes & 0xFFFFFFu) > 1 || std::popcount(farVotes & 0xFFFFFFu) >= kFarVotes;
		}

		// the last 24 votes show a loop: at most one echo of our dither AND all saw the value come back unmoved against our write
		// (no echo alone is no proof: an owner's uneven steps echo nothing either)
		[[nodiscard]] bool LoopShown() const noexcept
		{
			return std::popcount(ownerVotes & 0xFFFFFFu) <= 1 && std::popcount(loopVotes & 0xFFFFFFu) >= kLoopVotes;
		}

		void Enter(Watch a_watch) noexcept
		{
			if (a_watch == Watch::kProbe) {
				votes = 0;
				ownerVotes = 0;
				loopVotes = 0;
				farVotes = 0;
				haveX = false;
				if (!seeded) {
					seeded = true;
					rng = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(this) * 2654435761u) | 1u;  // each its own signs
				}
			}
			if (a_watch == Watch::kProbe) {
				haveLoopRatio = false;
			}
			if (a_watch == Watch::kFrozen) {
				// a hold starts on a loop's verdict: the value read last was a loop sample, so a quiet end keeps the held base
				lastFeedback = true;
				haveNewRatio = false;
			}
			watch = a_watch;
			frozen = a_watch == Watch::kFrozen;
		}

		void Leave(float a_current) noexcept
		{
			watch = Watch::kFollow;
			frozen = false;
			base = a_current;
			restorePending = false;
			drift = 0;
			lastRatio = 1.0f;
			cooldown = kCooldownFrames;
		}

		float NextSign() noexcept
		{
			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;
			return (rng & 1u) ? 1.0f : -1.0f;
		}

		float         driftFrom{ 0.0f };  // the base when the current run of steady drift began
		float         lastRatio{ 1.0f };
		int           drift{ 0 };  // consecutive frames the base moved by about the same ratio
		int           cooldown{ 0 }, votes{ 0 };
		std::uint32_t ownerVotes{ 0 };                 // the latest votes, a bit each, newest lowest: 1 = the owner's value
		std::uint32_t farVotes{ 0 };                   // the same votes: 1 = neither an echo nor a loop's place
		std::uint32_t loopVotes{ 0 };                  // the same votes: 1 = the value came back unmoved against our write
		float         sign{ 1.0f }, prevSign{ 1.0f };  // this frame's dither sign, and last frame's
		float         lastX{ 0.0f };
		float         lastRaw{ 0.0f };           // the raw read-back ratio's log, last vote frame
		float         newRatio{ 0.0f };          // held: a ratio the reads moved to, out of the loop's band, while the votes judge it
		int           newRatioVotes{ 0 };        // the vote count when that ratio first showed
		float         newRatioWrite{ 0.0f };     // our write it was read against then
		bool          newRatioFollows{ false };  // it was kept while that write moved
		bool          haveNewRatio{ false };
		float         lastToWrite{ 1.0f };    // following: the last read's ratio to our write
		float         follow{ 0.0f };         // the value read last time (a frozen vote measures against it)
		float         writtenFactor{ 1.0f };  // the factor our last write carried (the vote takes it back out)
		int           quiet{ 0 };             // held: frames in a row that gave only our own write back
		std::uint32_t quietFrame{ 0 };        // the frame the last read was counted in (0 = none known)
		float         restoreTo{ 0.0f };      // a collapse hold's base from before the drift, given back once the votes show a loop
		bool          restorePending{ false };
		float         loopLo{ 0.0f }, loopHi{ 0.0f };  // the band of ratios to our write the loop's samples have shown
		bool          haveLoopRatio{ false };
		bool          lastFeedback{ false };  // held: the last read kept the loop's ratio, so it was a loop sample, not the owner's
		bool          haveX{ false };
		std::uint32_t rng{ 1u };
		bool          seeded{ false };
	};
}
