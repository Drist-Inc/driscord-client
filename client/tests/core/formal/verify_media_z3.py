#!/usr/bin/env python3
"""Formal Z3 verification of core media invariants (UNSAT proofs + SAT mutants).

Models exact implementations in:
  - sysaudio/primed_ring.hpp  (PrimedRing::push, emplace, pop)
  - client/core/media/preview_chunks.cpp     (PreviewAssembler::receive)
  - client/core/media/audio/pcm.cpp          (scale_float_s16, LevelMeter::update)

Every theorem is proved UNSAT (no counterexample exists across all symbolic inputs)
and paired with a deliberate mutant proved SAT (confirming the check is non-vacuous).
"""

from __future__ import annotations

import sys
import z3


def z3_min(a, b):
    return z3.If(a <= b, a, b)


def z3_max(a, b):
    return z3.If(a >= b, a, b)


def z3_clamp(x, lo, hi):
    return z3.If(x < lo, lo, z3.If(x > hi, hi, x))


def check_unsat(name: str, solver: z3.Solver) -> None:
    res = solver.check()
    if res != z3.unsat:
        model = solver.model() if res == z3.sat else None
        raise AssertionError(f"[FAIL] {name}: expected UNSAT, got {res}; model={model}")
    print(f"  [UNSAT] {name}")


def check_sat_mutant(name: str, solver: z3.Solver) -> None:
    res = solver.check()
    if res != z3.sat:
        raise AssertionError(f"[FAIL] mutant {name}: expected SAT, got {res}")
    print(f"  [SAT  ] mutant {name}")


# ---------------------------------------------------------------------------
# 1. PrimedRing (sysaudio/primed_ring.hpp)
# ---------------------------------------------------------------------------

def _primed_ring_push_check(clamp_trim_target: bool = True) -> z3.Solver:
    s = z3.Solver()
    cap, raw_trim, head, size, n = z3.Ints("cap raw_trim head size n")
    trim = z3_min(raw_trim, cap) if clamp_trim_target else raw_trim

    # Preconditions / ring invariants
    s.add(cap >= 1, raw_trim >= 0, head >= 0, head < cap, size >= 0, size <= cap, n >= 0)

    def wrap(idx):
        return z3.If(idx < cap, idx, idx - cap)

    overflow = size + n > cap
    dropped = z3.If(overflow, size + n - trim, 0)
    queued = z3.If(overflow, z3_min(dropped, size), 0)
    head1 = z3.If(overflow, wrap(head + queued), head)
    size1 = z3.If(overflow, size - queued, size)
    skip = z3.If(overflow, dropped - queued, 0)
    rem0 = n - skip

    # First copy iteration
    tail0 = wrap(head1 + size1)
    run1 = z3.If(rem0 > 0, z3_min(rem0, cap - tail0), 0)
    rem1 = rem0 - run1
    size2 = size1 + run1

    # Second copy iteration (tail becomes 0)
    run2 = z3.If(rem1 > 0, z3_min(rem1, cap), 0)
    rem2 = rem1 - run2
    size3 = size2 + run2

    # Safety & functional properties:
    # 1. Valid subspan skip: 0 <= skip <= n
    # 2. wrap(head + queued) stays in [0, cap)
    # 3. wrap(head1 + size1) stays in [0, cap)
    # 4. Copy slices strictly in [0, cap)
    # 5. Loop terminates in <= 2 iterations (rem2 == 0)
    # 6. Iteration 2 never overwrites live unread elements [head1, head1 + size1)
    # 7. Post-invariants: 0 <= head1 < cap, 0 <= size3 <= cap
    # 8. Exact resulting size: overflow => size3 == trim, else size3 == size + n
    no_overwrite_live = z3.Implies(
        run2 > 0,
        z3.And(head1 + size1 <= cap, run2 <= head1),
    )
    ok = z3.And(
        skip >= 0,
        skip <= n,
        head1 >= 0,
        head1 < cap,
        size1 >= 0,
        size1 <= cap,
        tail0 >= 0,
        tail0 < cap,
        run1 >= 0,
        tail0 + run1 <= cap,
        run2 >= 0,
        run2 <= cap,
        rem2 == 0,
        no_overwrite_live,
        size3 >= 0,
        size3 <= cap,
        size3 == z3.If(overflow, trim, size + n),
    )
    s.add(z3.Not(ok))
    return s


def _primed_ring_emplace_check(early_return_on_trim_zero: bool = True) -> z3.Solver:
    s = z3.Solver()
    cap, raw_trim, head, size = z3.Ints("cap raw_trim head size")
    trim = z3_min(raw_trim, cap)
    s.add(cap >= 1, raw_trim >= 0, head >= 0, head < cap, size >= 0, size <= cap)

    def wrap(idx):
        return z3.If(idx < cap, idx, idx - cap)

    full = size == cap
    dropped = z3.If(full, size + 1 - trim, 0)
    queued = z3.If(full, z3_min(dropped, size), 0)
    head1 = z3.If(full, wrap(head + queued), head)
    size1 = z3.If(full, size - queued, size)
    early = z3.And(full, queued < dropped) if early_return_on_trim_zero else z3.BoolVal(False)

    write_idx = wrap(head1 + size1)
    size_final = z3.If(early, size1, size1 + 1)

    ok = z3.And(
        head1 >= 0,
        head1 < cap,
        size1 >= 0,
        size1 <= cap,
        z3.Implies(z3.Not(early), z3.And(size1 < cap, write_idx >= 0, write_idx < cap)),
        size_final >= 0,
        size_final <= cap,
        size_final == z3.If(full, trim, size + 1),
    )
    s.add(z3.Not(ok))
    return s


def _primed_ring_pop_check(drop_primed_on_short_read: bool = True) -> z3.Solver:
    s = z3.Solver()
    cap, thresh, head, size, count = z3.Ints("cap thresh head size count")
    primed = z3.Bool("primed")
    s.add(cap >= 1, thresh >= 0, head >= 0, head < cap, size >= 0, size <= cap, count >= 0)

    def wrap(idx):
        return z3.If(idx < cap, idx, idx - cap)

    blocked = z3.And(z3.Not(primed), size < thresh)
    primed_mid = z3.If(blocked, False, True)
    taken = z3.If(blocked, 0, z3_min(count, size))

    # Up to 2 read spans
    run1 = z3.If(taken > 0, z3_min(taken, cap - head), 0)
    head1 = z3.If(taken > 0, wrap(head + run1), head)
    size1 = size - run1
    left1 = taken - run1

    run2 = z3.If(left1 > 0, z3_min(left1, cap - head1), 0)
    head2 = z3.If(left1 > 0, wrap(head1 + run2), head1)
    size2 = size1 - run2
    left2 = left1 - run2

    if drop_primed_on_short_read:
        primed_out = z3.If(blocked, False, z3.If(taken < count, False, primed_mid))
    else:
        primed_out = primed_mid

    ok = z3.And(
        head2 >= 0,
        head2 < cap,
        size2 >= 0,
        size2 <= cap,
        size2 == size - taken,
        left2 == 0,
        run1 >= 0,
        head + run1 <= cap,
        run2 >= 0,
        head1 + run2 <= cap,
        z3.Implies(blocked, z3.And(taken == 0, z3.Not(primed_out))),
        z3.Implies(z3.And(z3.Not(blocked), taken < count), z3.And(size2 == 0, z3.Not(primed_out))),
    )
    s.add(z3.Not(ok))
    return s


def verify_primed_ring() -> None:
    print("PrimedRing:")
    check_unsat("push_bounds_termination_and_no_overwrite", _primed_ring_push_check(True))
    check_sat_mutant("push_unclamped_trim_target", _primed_ring_push_check(False))
    check_unsat("emplace_bounds_and_trim_zero_safety", _primed_ring_emplace_check(True))
    check_sat_mutant("emplace_missing_trim_zero_guard", _primed_ring_emplace_check(False))
    check_unsat("pop_bounds_termination_and_priming", _primed_ring_pop_check(True))
    check_sat_mutant("pop_missing_unprime_on_underrun", _primed_ring_pop_check(False))


# ---------------------------------------------------------------------------
# 2. PreviewAssembler (client/core/media/preview_chunks.cpp)
# ---------------------------------------------------------------------------

def _preview_assembler_step(
    *,
    check_duplicate_offset: bool = True,
    discard_on_complete: bool = True,
    monotonic_newest_guard: bool = True,
) -> z3.Solver:
    s = z3.Solver()
    k_max, k_chunk, k_timeout = z3.Ints("k_max k_chunk k_timeout")
    s.add(k_max >= 1, k_chunk >= 1, k_timeout >= 1)

    # Pre-state
    total, fsize, started, newest, finished = z3.Ints("total fsize started newest finished")

    def inv(t, fs, nid, fid):
        return z3.And(
            t >= 0,
            t <= k_max,
            fs >= 0,
            nid >= 0,
            fid >= 0,
            z3.Implies(t == 0, fs == 0),
            z3.Implies(t > 0, z3.And(fs < t, nid > 0)),
        )

    s.add(inv(total, fsize, newest, finished))

    # Inputs
    payload_len, frame_id, c_total, offset, now = z3.Ints("payload_len frame_id c_total offset now")
    s.add(payload_len >= 0, frame_id >= 0, c_total >= 0, offset >= 0)

    # Step 1: timeout discard
    timed_out = z3.And(total > 0, now - started >= k_timeout)
    t1 = z3.If(timed_out, 0, total)
    fs1 = z3.If(timed_out, 0, fsize)
    st1 = z3.If(timed_out, 0, started)

    # Step 2: header/payload validation
    valid_chunk = z3.And(
        payload_len >= 1,
        payload_len <= k_chunk,
        frame_id > 0,
        c_total > 0,
        c_total <= k_max,
        offset < c_total,
        payload_len <= c_total - offset,
    )

    # Step 3: finished_id update on final chunk
    is_final_chunk = z3.And(valid_chunk, payload_len == c_total - offset)
    fid_next = z3.If(is_final_chunk, z3_max(finished, frame_id), finished)

    # Step 4: frame_id ordering
    older = frame_id < newest if monotonic_newest_guard else z3.BoolVal(False)
    newer = frame_id > newest

    # When valid_chunk and not older:
    # Branch A: newer
    #   discard(); newest = frame_id; if offset != 0 return; else total = c_total; started = now
    # Branch B: equal (frame_id == newest), if t1 == 0 return
    # Then check: if c_total != t2 or offset > fs2: discard(); return
    # If offset < fs2: return (duplicate)
    # Else: fs3 = fs2 + payload_len; if fs3 == t2: completed = fs3; discard()
    accept_order = z3.And(valid_chunk, z3.Not(older))
    nid_next = z3.If(z3.And(accept_order, newer), frame_id, newest)

    t2 = z3.If(
        z3.Not(accept_order),
        t1,
        z3.If(newer, z3.If(offset == 0, c_total, 0), t1),
    )
    fs2 = z3.If(
        z3.Not(accept_order),
        fs1,
        z3.If(newer, 0, fs1),
    )
    st2 = z3.If(
        z3.Not(accept_order),
        st1,
        z3.If(newer, z3.If(offset == 0, now, 0), st1),
    )

    proceed = z3.And(
        accept_order,
        z3.If(newer, offset == 0, t1 > 0),
    )
    mismatch_or_gap = z3.And(proceed, z3.Or(c_total != t2, offset > fs2))
    duplicate = z3.And(
        proceed,
        z3.Not(mismatch_or_gap),
        offset < fs2 if check_duplicate_offset else z3.BoolVal(False),
    )
    append = z3.And(proceed, z3.Not(mismatch_or_gap), z3.Not(duplicate))
    fs_appended = fs2 + payload_len
    completed = z3.And(append, fs_appended == t2)

    t_out = z3.If(
        mismatch_or_gap,
        0,
        z3.If(completed, 0 if discard_on_complete else t2, t2),
    )
    fs_out = z3.If(
        mismatch_or_gap,
        0,
        z3.If(completed, 0 if discard_on_complete else fs_appended, z3.If(append, fs_appended, fs2)),
    )
    st_out = z3.If(
        mismatch_or_gap,
        0,
        z3.If(completed, 0 if discard_on_complete else st2, st2),
    )

    # Properties:
    # 1. Inductive state invariant preserved
    # 2. Monotonicity of newest_id and finished_id
    # 3. Older frames (frame_id < newest_id) never mutate active assembly or complete
    # 4. Completed frame has exact length c_total in [1, k_max] and advances finished_id
    # 5. Duplicate chunks never mutate frame size or started_at
    # 6. Appended size never exceeds total
    ok = z3.And(
        inv(t_out, fs_out, nid_next, fid_next),
        nid_next >= newest,
        fid_next >= finished,
        z3.Implies(frame_id < newest, z3.And(t_out == t1, fs_out == fs1, z3.Not(completed))),
        z3.Implies(append, fs_appended <= t2),
        z3.Implies(completed, z3.And(fs_appended == c_total, c_total >= 1, c_total <= k_max, fid_next >= frame_id)),
        z3.Implies(
            z3.And(proceed, z3.Not(mismatch_or_gap), offset < fs2),
            z3.And(fs_out == fs2, st_out == st2, z3.Not(completed)),
        ),
    )
    s.add(z3.Not(ok))
    return s


def _preview_offset_u32_overflow(safe_subtraction_check: bool = True) -> z3.Solver:
    """Bit-exact uint32_t check: payload <= total - offset vs wrapping offset + payload <= total."""
    s = z3.Solver()
    total = z3.BitVec("total", 32)
    offset = z3.BitVec("offset", 32)
    payload = z3.BitVec("payload", 32)
    k_max = z3.BitVecVal(256 * 1024, 32)

    s.add(z3.UGT(total, 0), z3.ULE(total, k_max), z3.ULT(offset, total), z3.UGT(payload, 0))
    if safe_subtraction_check:
        s.add(z3.ULE(payload, total - offset))
    else:
        # Wrapping addition check!
        s.add(z3.ULE(offset + payload, total))

    # True mathematical sum (in 64-bit) must stay <= total
    sum64 = z3.ZeroExt(32, offset) + z3.ZeroExt(32, payload)
    s.add(z3.UGT(sum64, z3.ZeroExt(32, total)))
    return s


def verify_preview_assembler() -> None:
    print("PreviewAssembler:")
    check_unsat("inductive_invariants_monotonicity_and_duplicates", _preview_assembler_step())
    check_sat_mutant("missing_duplicate_offset_guard", _preview_assembler_step(check_duplicate_offset=False))
    check_sat_mutant("missing_discard_on_complete", _preview_assembler_step(discard_on_complete=False))
    check_sat_mutant("missing_older_frame_rejection", _preview_assembler_step(monotonic_newest_guard=False))
    check_unsat("u32_subtraction_check_no_wraparound", _preview_offset_u32_overflow(True))
    check_sat_mutant("u32_addition_check_wraparound_overflow", _preview_offset_u32_overflow(False))


# ---------------------------------------------------------------------------
# 3. PCM scaling & LevelMeter (client/core/media/audio/pcm.cpp)
# ---------------------------------------------------------------------------

def _pcm_scale_and_meter_check(clamp_scale: bool = True, floor_silence: bool = True) -> z3.Solver:
    s = z3.Solver()
    sample, gain = z3.Reals("sample gain")
    k_min, k_max = z3.RealVal(-32768), z3.RealVal(32767)
    scaled = z3_clamp(sample * gain, k_min, k_max) if clamp_scale else sample * gain

    level, input_db = z3.Reals("level input_db")
    k_fall, k_silence = z3.RealVal(3), z3.RealVal(-60)
    s.add(level >= k_silence)
    next_level = (
        z3_max(z3_max(input_db, level - k_fall), k_silence)
        if floor_silence
        else z3_max(input_db, level - k_fall)
    )

    ok = z3.And(
        scaled >= k_min,
        scaled <= k_max,
        z3.Implies(sample == 0, scaled == 0),
        z3.Implies(gain == 0, scaled == 0),
        next_level >= k_silence,
        next_level >= input_db,
        next_level >= level - k_fall,
    )
    s.add(z3.Not(ok))
    return s


def verify_pcm() -> None:
    print("PCM / LevelMeter:")
    check_unsat("scale_clamp_and_level_meter_bounds", _pcm_scale_and_meter_check(True, True))
    check_sat_mutant("scale_without_clamp", _pcm_scale_and_meter_check(False, True))
    check_sat_mutant("level_meter_without_silence_floor", _pcm_scale_and_meter_check(True, False))


def main() -> int:
    verify_primed_ring()
    verify_preview_assembler()
    verify_pcm()
    print("All media Z3 proofs (UNSAT) and mutant refutations (SAT) passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
