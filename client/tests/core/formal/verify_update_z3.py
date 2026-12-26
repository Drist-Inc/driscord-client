#!/usr/bin/env python3
"""Formal Z3 verification of self-update invariants (UNSAT proofs + SAT mutants).

Models exact implementations in:
  - client/core/update/version.cpp  (Version::operator<=> SemVer ordering)
  - client/core/update/recovery.cpp (failed, begin_launch, end_trial crash recovery)
  - client/core/update/policy.cpp   (compatible, start_download, make_view, Timers::fired)

Every theorem is proved UNSAT and paired with a deliberate SAT mutant.
"""

from __future__ import annotations

import sys
import z3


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
# 1. SemVer Version ordering (client/core/update/version.cpp)
# ---------------------------------------------------------------------------

class SymVersion:
    """Symbolic SemVer: (major, minor, patch) + prerelease of length 0..2.

    Each identifier has kind (is_num: Bool), numeric value (Int >= 0), and
    alphanumeric lex rank (Int >= 0). Length 0..2 covers all distinct pairwise
    comparison shapes (empty vs non-empty, first-id diff, second-id diff, length diff).
    """

    def __init__(self, prefix: str):
        self.maj = z3.Int(f"{prefix}_maj")
        self.min = z3.Int(f"{prefix}_min")
        self.pat = z3.Int(f"{prefix}_pat")
        self.plen = z3.Int(f"{prefix}_plen")
        self.num0 = z3.Bool(f"{prefix}_num0")
        self.val0 = z3.Int(f"{prefix}_val0")
        self.num1 = z3.Bool(f"{prefix}_num1")
        self.val1 = z3.Int(f"{prefix}_val1")

    def domain(self):
        return z3.And(
            self.maj >= 0,
            self.min >= 0,
            self.pat >= 0,
            self.plen >= 0,
            self.plen <= 2,
            self.val0 >= 0,
            self.val1 >= 0,
            # Canonical unused slots so structural equality == semantic equality
            z3.Implies(self.plen < 1, z3.And(z3.Not(self.num0), self.val0 == 0)),
            z3.Implies(self.plen < 2, z3.And(z3.Not(self.num1), self.val1 == 0)),
        )


def _cmp_int(a, b):
    return z3.If(a < b, -1, z3.If(a > b, 1, 0))


def _cmp_id(num_a, val_a, num_b, val_b, numeric_lt_alpha: bool = True):
    both_num = z3.And(num_a, num_b)
    both_alpha = z3.And(z3.Not(num_a), z3.Not(num_b))
    if numeric_lt_alpha:
        mixed = z3.If(num_a, -1, 1)
    else:
        mixed = z3.If(num_a, 1, -1)
    return z3.If(z3.Or(both_num, both_alpha), _cmp_int(val_a, val_b), mixed)


def version_cmp(
    a: SymVersion,
    b: SymVersion,
    *,
    release_gt_prerelease: bool = True,
    numeric_lt_alpha: bool = True,
    compare_length: bool = True,
):
    c_maj = _cmp_int(a.maj, b.maj)
    c_min = _cmp_int(a.min, b.min)
    c_pat = _cmp_int(a.pat, b.pat)
    c_core = z3.If(c_maj != 0, c_maj, z3.If(c_min != 0, c_min, c_pat))

    a_empty = a.plen == 0
    b_empty = b.plen == 0
    c_id0 = _cmp_id(a.num0, a.val0, b.num0, b.val0, numeric_lt_alpha=numeric_lt_alpha)
    c_id1 = _cmp_id(a.num1, a.val1, b.num1, b.val1, numeric_lt_alpha=numeric_lt_alpha)
    c_len = _cmp_int(a.plen, b.plen) if compare_length else z3.IntVal(0)

    c_nonempty = z3.If(
        c_id0 != 0,
        c_id0,
        z3.If(z3.And(a.plen >= 2, b.plen >= 2, c_id1 != 0), c_id1, c_len),
    )

    if release_gt_prerelease:
        c_pre = z3.If(
            z3.And(a_empty, b_empty),
            0,
            z3.If(a_empty, 1, z3.If(b_empty, -1, c_nonempty)),
        )
    else:
        c_pre = z3.If(
            z3.And(a_empty, b_empty),
            0,
            z3.If(a_empty, -1, z3.If(b_empty, 1, c_nonempty)),
        )
    return z3.If(c_core != 0, c_core, c_pre)


def version_eq(a: SymVersion, b: SymVersion):
    return z3.And(
        a.maj == b.maj,
        a.min == b.min,
        a.pat == b.pat,
        a.plen == b.plen,
        a.num0 == b.num0,
        a.val0 == b.val0,
        a.num1 == b.num1,
        a.val1 == b.val1,
    )


def _version_order_check(**kwargs) -> z3.Solver:
    s = z3.Solver()
    a, b, c = SymVersion("a"), SymVersion("b"), SymVersion("c")
    s.add(a.domain(), b.domain(), c.domain())

    ab = version_cmp(a, b, **kwargs)
    ba = version_cmp(b, a, **kwargs)
    bc = version_cmp(b, c, **kwargs)
    ac = version_cmp(a, c, **kwargs)
    aa = version_cmp(a, a, **kwargs)

    # Strict total order + SemVer precedence laws
    irrefl = aa == 0
    antisym = ab == -ba
    trans_lt = z3.Implies(z3.And(ab < 0, bc < 0), ac < 0)
    trans_eq = z3.Implies(z3.And(ab == 0, bc == 0), ac == 0)
    eq_iff_zero = (ab == 0) == version_eq(a, b)
    pre_lt_rel = z3.Implies(
        z3.And(a.maj == b.maj, a.min == b.min, a.pat == b.pat, a.plen > 0, b.plen == 0),
        ab < 0,
    )
    num_lt_alpha = z3.Implies(
        z3.And(a.maj == b.maj, a.min == b.min, a.pat == b.pat, a.plen >= 1, b.plen >= 1, a.num0, z3.Not(b.num0)),
        ab < 0,
    )

    s.add(z3.Not(z3.And(irrefl, antisym, trans_lt, trans_eq, eq_iff_zero, pre_lt_rel, num_lt_alpha)))
    return s


def verify_version_ordering() -> None:
    print("Version SemVer ordering:")
    check_unsat("strict_total_order_and_semver_precedence", _version_order_check())
    check_sat_mutant("flipped_release_vs_prerelease", _version_order_check(release_gt_prerelease=False))
    check_sat_mutant("flipped_numeric_vs_alphanumeric", _version_order_check(numeric_lt_alpha=False))
    check_sat_mutant("missing_prerelease_length_tiebreaker", _version_order_check(compare_length=False))


# ---------------------------------------------------------------------------
# 2. Crash recovery & trial settlement (client/core/update/recovery.cpp)
# ---------------------------------------------------------------------------

SWAPPING, INSTALLED = 0, 1
SETTLED, ON_TRIAL, ROLLED_BACK = 0, 1, 2


def _recovery_begin_launch_check(
    *,
    failed_launches_threshold: int = 2,
    check_running_zero: bool = True,
) -> z3.Solver:
    s = z3.Solver()
    portable = z3.Bool("portable")
    has_pending = z3.Bool("has_pending")
    state = z3.Int("state")
    total_procs, running = z3.Ints("total_procs running")
    rollback_ok = z3.Bool("rollback_ok")

    s.add(z3.Or(state == SWAPPING, state == INSTALLED))
    s.add(total_procs >= 0, running >= 0, running <= total_procs)
    died = total_procs - running

    running_guard = (running == 0) if check_running_zero else z3.BoolVal(True)
    is_failed = z3.If(
        state == SWAPPING,
        running_guard,
        z3.And(running_guard, died >= failed_launches_threshold),
    )

    # begin_launch transition
    does_rollback = z3.And(portable, has_pending, is_failed)
    cleared_pending = z3.And(does_rollback, rollback_ok)
    launch = z3.If(
        z3.Or(z3.Not(portable), z3.Not(has_pending)),
        SETTLED,
        z3.If(
            is_failed,
            z3.If(rollback_ok, ROLLED_BACK, SETTLED),
            z3.If(state == SWAPPING, SETTLED, ON_TRIAL),
        ),
    )
    procs_after = z3.If(launch == ON_TRIAL, total_procs + 1, z3.If(cleared_pending, 0, total_procs))

    # Required crash-consistency properties:
    # 1. Never roll back while ANY tracked process is still alive
    no_rollback_while_alive = z3.Implies(running > 0, z3.Not(does_rollback))
    # 2. Portable + Swapping + 0 alive processes ALWAYS attempts rollback
    swapping_dead_rolls_back = z3.Implies(
        z3.And(portable, has_pending, state == SWAPPING, running == 0),
        does_rollback,
    )
    # 3. Portable + Installed + 0 alive: died < 2 => OnTrial (+1 process); died >= 2 => rollback
    installed_threshold = z3.Implies(
        z3.And(portable, has_pending, state == INSTALLED, running == 0),
        z3.And(
            z3.Implies(died < 2, z3.And(launch == ON_TRIAL, z3.Not(does_rollback), procs_after == total_procs + 1)),
            z3.Implies(died >= 2, does_rollback),
        ),
    )
    # 4. Pending marker is NEVER cleared when rollback fails (so next launch retries)
    failed_rollback_keeps_pending = z3.Implies(z3.And(does_rollback, z3.Not(rollback_ok)), z3.Not(cleared_pending))

    s.add(z3.Not(z3.And(no_rollback_while_alive, swapping_dead_rolls_back, installed_threshold, failed_rollback_keeps_pending)))
    return s


def _recovery_end_trial_check(
    *,
    require_installed: bool = True,
    require_current_member: bool = True,
) -> z3.Solver:
    s = z3.Solver()
    portable = z3.Bool("portable")
    has_pending = z3.Bool("has_pending")
    state = z3.Int("state")
    self_in_procs = z3.Bool("self_in_procs")
    s.add(z3.Or(state == SWAPPING, state == INSTALLED))

    cond = z3.And(
        portable,
        has_pending,
        (state == INSTALLED) if require_installed else z3.BoolVal(True),
        self_in_procs if require_current_member else z3.BoolVal(True),
    )

    # Properties:
    # 1. Never clears a Pending::Swapping marker
    # 2. Never clears a trial that does not contain current_process()
    # 3. Never clears on non-portable installs
    # 4. Always clears when portable && Installed && current_process() is listed
    ok = z3.And(
        z3.Implies(state == SWAPPING, z3.Not(cond)),
        z3.Implies(z3.Not(self_in_procs), z3.Not(cond)),
        z3.Implies(z3.Not(portable), z3.Not(cond)),
        z3.Implies(z3.And(portable, has_pending, state == INSTALLED, self_in_procs), cond),
    )
    s.add(z3.Not(ok))
    return s


def verify_recovery() -> None:
    print("Update recovery:")
    check_unsat("begin_launch_crash_consistency_and_2crash_threshold", _recovery_begin_launch_check())
    check_sat_mutant("begin_launch_1crash_premature_rollback", _recovery_begin_launch_check(failed_launches_threshold=1))
    check_sat_mutant("begin_launch_rollback_while_process_alive", _recovery_begin_launch_check(check_running_zero=False))
    check_unsat("end_trial_ownership_and_swapping_protection", _recovery_end_trial_check())
    check_sat_mutant("end_trial_clears_swapping_marker", _recovery_end_trial_check(require_installed=False))
    check_sat_mutant("end_trial_clears_unrelated_trial", _recovery_end_trial_check(require_current_member=False))


# ---------------------------------------------------------------------------
# 3. UpdateService policy & Timers (client/core/update/policy.cpp)
# ---------------------------------------------------------------------------

def _update_policy_gates_check(
    *,
    enforce_compatible: bool = True,
    enforce_origin: bool = True,
    block_restart_when_required: bool = True,
) -> z3.Solver:
    s = z3.Solver()
    has_min = z3.Bool("has_min")
    cur_ver, min_ver, offer_ver = z3.Ints("cur_ver min_ver offer_ver")
    origin_nonempty = z3.Bool("origin_nonempty")
    origin_matches = z3.Bool("origin_matches")
    notice_visible = z3.Bool("notice_visible")
    auto_updates = z3.Bool("auto_updates")
    check_wanted = z3.Bool("check_wanted")
    failed_same = z3.Bool("failed_same")
    is_apk = z3.Bool("is_apk")
    ready_in_place = z3.Bool("ready_in_place")

    def compatible(v):
        return z3.Or(z3.Not(has_min), v >= min_ver)

    update_required = z3.Not(compatible(cur_ver))
    offer_ok = compatible(offer_ver)
    url_ok = z3.And(origin_nonempty, origin_matches)

    # start_download gate
    starts_download = z3.And(
        offer_ok if enforce_compatible else z3.BoolVal(True),
        url_ok if enforce_origin else z3.BoolVal(True),
    )

    # make_view install_on_restart gate
    install_on_restart = z3.And(
        notice_visible,
        auto_updates,
        z3.Not(update_required) if block_restart_when_required else z3.BoolVal(True),
        z3.Not(check_wanted),
        z3.Not(failed_same),
        z3.Not(is_apk),
        ready_in_place,
    )

    ok = z3.And(
        z3.Implies(starts_download, z3.And(offer_ok, origin_nonempty, origin_matches)),
        z3.Implies(z3.And(has_min, offer_ver < min_ver), z3.Not(starts_download)),
        z3.Implies(update_required, z3.Not(install_on_restart)),
        z3.Implies(is_apk, z3.Not(install_on_restart)),
        z3.Implies(failed_same, z3.Not(install_on_restart)),
    )
    s.add(z3.Not(ok))
    return s


def _update_timers_check(reject_zero_serial: bool = True, disarm_on_fire: bool = True) -> z3.Solver:
    s = z3.Solver()
    armed, serial, at = z3.Ints("armed serial at")
    s.add(armed >= 0, serial >= 0, armed <= serial, at >= 0)

    # Fire once with `at`
    matched1 = z3.And(at != 0, armed == at) if reject_zero_serial else (armed == at)
    armed1 = z3.If(z3.And(matched1, disarm_on_fire), 0, armed)

    # Attempt to fire a second time with the exact same `at`
    matched2 = z3.And(at != 0, armed1 == at) if reject_zero_serial else (armed1 == at)

    ok = z3.And(
        z3.Implies(armed == 0, z3.Not(matched1)),
        z3.Implies(at == 0, z3.Not(matched1)),
        z3.Implies(matched1, z3.Not(matched2)),
    )
    s.add(z3.Not(ok))
    return s


def verify_update_policy() -> None:
    print("UpdateService policy & timers:")
    check_unsat("download_origin_compatibility_and_restart_gates", _update_policy_gates_check())
    check_sat_mutant("download_missing_min_version_gate", _update_policy_gates_check(enforce_compatible=False))
    check_sat_mutant("download_missing_origin_gate", _update_policy_gates_check(enforce_origin=False))
    check_sat_mutant("install_on_restart_allowed_when_update_required", _update_policy_gates_check(block_restart_when_required=False))
    check_unsat("timers_no_zero_or_double_fire", _update_timers_check())
    check_sat_mutant("timers_zero_serial_fires_disarmed", _update_timers_check(reject_zero_serial=False))
    check_sat_mutant("timers_missing_disarm_allows_double_fire", _update_timers_check(disarm_on_fire=False))


def main() -> int:
    verify_version_ordering()
    verify_recovery()
    verify_update_policy()
    print("All update Z3 proofs (UNSAT) and mutant refutations (SAT) passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
