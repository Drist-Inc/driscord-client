#!/usr/bin/env python3
"""Formal Z3 verification of call policy state machines (UNSAT proofs + SAT mutants).

Models exact implementations in:
  - client/core/call/policy/reconnect.cpp     (Reconnect full transition relation + next_delay)
  - client/core/call/policy/focus.cpp         (FocusPolicy full transition relation)
  - client/core/call/policy/tile_controls.cpp (tile_controls decision table)

Every theorem is proved UNSAT and paired with a deliberate SAT mutant (including
the exact mutant for the real Reconnect::end() migrating_ reset bug).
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
# 1. Reconnect state machine (client/core/call/policy/reconnect.cpp)
# ---------------------------------------------------------------------------

ST_IDLE = 0
ST_AWAITING_TOKEN = 1
ST_JOINING = 2
ST_UP = 3
ST_WAITING_JOIN = 4
ST_WAITING_RESUME = 5
ST_RESUMING = 6

T_RETRY = 0
T_NET = 1
T_TOKEN = 2
T_BUDGET = 3
T_NOTICE = 4

REJOIN_SERVER = 0
REJOIN_ROUTE = 1
REJOIN_MIGRATION = 2


class ReconnectState:
    def __init__(self, prefix: str):
        self.stage = z3.Int(f"{prefix}_stage")
        self.has_joined = z3.Bool(f"{prefix}_has_joined")
        self.migrating = z3.Bool(f"{prefix}_migrating")
        self.armed = [z3.Int(f"{prefix}_armed_{i}") for i in range(5)]
        self.attempts = z3.Int(f"{prefix}_attempts")
        self.refusals = z3.Int(f"{prefix}_refusals")
        self.serial = z3.Int(f"{prefix}_serial")
        self.request = z3.Int(f"{prefix}_request")
        self.called_migrate = z3.Bool(f"{prefix}_called_migrate")
        self.called_connect = z3.Bool(f"{prefix}_called_connect")

    def tuple_fields(self):
        return (
            self.stage,
            self.has_joined,
            self.migrating,
            *self.armed,
            self.attempts,
            self.refusals,
            self.serial,
            self.request,
            self.called_migrate,
            self.called_connect,
        )


def _ite_state(cond, a, b):
    return tuple(z3.If(cond, x, y) for x, y in zip(a, b))


def _reconnect_invariant(s: ReconnectState):
    stage = s.stage
    all_timers_zero = z3.And(*[a == 0 for a in s.armed])
    timers_bounded = z3.And(*[z3.And(a >= 0, a <= s.serial) for a in s.armed])
    return z3.And(
        stage >= ST_IDLE,
        stage <= ST_RESUMING,
        s.attempts >= 0,
        s.refusals >= 0,
        s.serial >= 0,
        s.request >= 0,
        timers_bounded,
        z3.Implies(stage == ST_IDLE, z3.And(all_timers_zero, z3.Not(s.migrating))),
        z3.Implies(s.migrating, s.has_joined),
        z3.Implies(stage == ST_UP, z3.And(s.has_joined, z3.Not(s.migrating))),
        z3.Implies(
            stage == ST_AWAITING_TOKEN,
            z3.And(
                s.armed[T_TOKEN] > 0,
                s.armed[T_RETRY] == 0,
                s.armed[T_BUDGET] == 0,
                s.armed[T_NOTICE] == 0,
            ),
        ),
        z3.Implies(
            z3.Or(stage == ST_WAITING_JOIN, stage == ST_WAITING_RESUME),
            s.armed[T_RETRY] > 0,
        ),
        z3.Implies(z3.Or(stage == ST_WAITING_RESUME, stage == ST_RESUMING), s.has_joined),
    )


def _reconnect_step_tuple(
    s: ReconnectState,
    ev,
    ev_req,
    ev_access_ok,
    ev_status_refused,
    ev_status_4xx,
    ev_rejoin_reason,
    ev_timer_id,
    ev_timer_serial,
    *,
    clear_migrating_in_end: bool = True,
    clear_timers_in_end: bool = True,
    reject_zero_timer_serial: bool = True,
):
    cur = (
        s.stage,
        s.has_joined,
        s.migrating,
        s.armed[0],
        s.armed[1],
        s.armed[2],
        s.armed[3],
        s.armed[4],
        s.attempts,
        s.refusals,
        s.serial,
        s.request,
        z3.BoolVal(False),
        z3.BoolVal(False),
    )

    def helper_end(st):
        _, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        return (
            z3.IntVal(ST_IDLE),
            hj,
            z3.BoolVal(False) if clear_migrating_in_end else mig,
            z3.IntVal(0) if clear_timers_in_end else a0,
            z3.IntVal(0) if clear_timers_in_end else a1,
            z3.IntVal(0) if clear_timers_in_end else a2,
            z3.IntVal(0) if clear_timers_in_end else a3,
            z3.IntVal(0) if clear_timers_in_end else a4,
            att,
            ref,
            ser,
            req,
            cm,
            cc,
        )

    def helper_ask_token(st):
        _, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        nser = ser + 1
        return (
            z3.IntVal(ST_AWAITING_TOKEN),
            hj,
            mig,
            z3.IntVal(0),
            a1,
            nser,
            z3.IntVal(0),
            z3.IntVal(0),
            att,
            ref,
            nser,
            req + 1,
            cm,
            cc,
        )

    def helper_wait(st, resume: bool):
        _, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        nser = ser + 1
        return (
            z3.IntVal(ST_WAITING_RESUME if resume else ST_WAITING_JOIN),
            hj,
            mig,
            nser,
            a1,
            a2,
            a3,
            a4,
            att + 1,
            ref,
            nser,
            req,
            cm,
            cc,
        )

    def helper_start_resume(st):
        _, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        s_budget = ser + 1
        s_notice = ser + 2
        s_retry = ser + 3
        return (
            z3.IntVal(ST_WAITING_RESUME),
            hj,
            mig,
            s_retry,
            a1,
            a2,
            s_budget,
            s_notice,
            z3.IntVal(1),
            ref,
            s_retry,
            req,
            cm,
            cc,
        )

    def helper_token_failed(st):
        stg, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        disarmed = (stg, hj, mig, a0, a1, z3.IntVal(0), a3, a4, att, ref, ser, req, cm, cc)
        return _ite_state(
            stg != ST_AWAITING_TOKEN,
            st,
            _ite_state(z3.Not(hj), helper_end(disarmed), helper_wait(disarmed, False)),
        )

    def helper_rejoin(st, reason):
        stg, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        # Migration in Up:
        mig_up = helper_ask_token(
            (stg, hj, z3.BoolVal(True), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), ser, req, cm, cc)
        )
        # Non-migration / fallback path: migrating_ = false
        cleared_mig = (stg, hj, z3.BoolVal(False), a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc)
        route_reset = helper_ask_token(
            (stg, hj, z3.BoolVal(False), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), z3.IntVal(0), ser, req, cm, cc)
        )
        route_branch = _ite_state(stg == ST_UP, cleared_mig, route_reset)
        other_branch = _ite_state(
            z3.Or(stg == ST_AWAITING_TOKEN, stg == ST_WAITING_JOIN),
            cleared_mig,
            helper_ask_token(cleared_mig),
        )
        non_mig_path = _ite_state(reason == REJOIN_ROUTE, route_branch, other_branch)
        mig_branch = _ite_state(mig, st, _ite_state(stg == ST_UP, mig_up, non_mig_path))
        return _ite_state(stg == ST_IDLE, st, _ite_state(reason == REJOIN_MIGRATION, mig_branch, non_mig_path))

    def helper_retry_now(st):
        stg, hj, mig, a0, a1, a2, a3, a4, att, ref, ser, req, cm, cc = st
        resuming = (z3.IntVal(ST_RESUMING), hj, mig, z3.IntVal(0), a1, a2, a3, a4, att, ref, ser, req, cm, cc)
        return _ite_state(
            stg == ST_WAITING_JOIN,
            helper_ask_token(st),
            _ite_state(stg == ST_WAITING_RESUME, resuming, st),
        )

    # Event 0: join()
    ev_join = _ite_state(
        s.stage != ST_IDLE,
        cur,
        helper_ask_token(
            (
                s.stage,
                z3.BoolVal(False),
                z3.BoolVal(False) if clear_migrating_in_end else s.migrating,
                s.armed[0],
                s.armed[1],
                s.armed[2],
                s.armed[3],
                s.armed[4],
                z3.IntVal(0),
                z3.IntVal(0),
                s.serial,
                s.request,
                z3.BoolVal(False),
                z3.BoolVal(False),
            )
        ),
    )

    # Event 1: leave()
    cur_leave_mig = (cur[0], cur[1], z3.BoolVal(False), *cur[3:])
    ev_leave = _ite_state(s.stage != ST_IDLE, helper_end(cur_leave_mig), cur_leave_mig)

    # Event 2: token(req, access_ok)
    tok_match = z3.And(s.stage == ST_AWAITING_TOKEN, ev_req == s.request)
    tok_disarmed = (cur[0], cur[1], cur[2], cur[3], cur[4], z3.IntVal(0), *cur[6:])
    tok_dial = (
        z3.IntVal(ST_JOINING),
        s.has_joined,
        s.migrating,
        s.armed[0],
        s.armed[1],
        z3.IntVal(0),
        s.armed[3],
        s.armed[4],
        s.attempts,
        s.refusals,
        s.serial,
        s.request,
        s.migrating,
        z3.Not(s.migrating),
    )
    ev_token = _ite_state(
        z3.Not(tok_match),
        cur,
        _ite_state(ev_access_ok, tok_dial, helper_token_failed(tok_disarmed)),
    )

    # Event 3: connected()
    ev_connected = _ite_state(
        z3.Or(s.stage == ST_JOINING, s.stage == ST_RESUMING),
        (
            z3.IntVal(ST_UP),
            z3.BoolVal(True),
            z3.BoolVal(False),
            z3.IntVal(0),
            z3.IntVal(0),
            z3.IntVal(0),
            z3.IntVal(0),
            z3.IntVal(0),
            z3.IntVal(0),
            z3.IntVal(0),
            s.serial,
            s.request,
            z3.BoolVal(False),
            z3.BoolVal(False),
        ),
        cur,
    )

    # Event 4: disconnected(status)
    inc_ref = (cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8], s.refusals + 1, cur[10], cur[11], cur[12], cur[13])
    joining_disc = _ite_state(
        ev_status_refused,
        _ite_state(s.refusals + 1 > 1, helper_end(inc_ref), helper_ask_token(inc_ref)),
        helper_wait(cur, False),
    )
    resuming_disc = _ite_state(ev_status_4xx, helper_rejoin(cur, z3.IntVal(REJOIN_SERVER)), helper_wait(cur, True))
    ev_disconnected = _ite_state(
        s.stage == ST_UP,
        helper_start_resume(cur),
        _ite_state(s.stage == ST_RESUMING, resuming_disc, _ite_state(s.stage == ST_JOINING, joining_disc, cur)),
    )

    # Event 5: session_replaced / afk / server_disconnect
    ev_force_end = _ite_state(s.stage != ST_IDLE, helper_end(cur), cur)

    # Event 6: resume_requested()
    ev_resume_req = _ite_state(
        z3.Or(s.stage == ST_IDLE, s.stage == ST_AWAITING_TOKEN, s.stage == ST_WAITING_JOIN),
        cur,
        _ite_state(
            z3.Not(s.has_joined),
            helper_rejoin(cur, z3.IntVal(REJOIN_SERVER)),
            _ite_state(
                z3.Or(s.stage == ST_RESUMING, s.stage == ST_WAITING_RESUME),
                helper_wait(cur, True),
                helper_start_resume(cur),
            ),
        ),
    )

    # Event 7: rejoin_requested(reason)
    ev_rejoin_req = helper_rejoin(cur, ev_rejoin_reason)

    # Event 8: network_changed()
    net_ser = s.serial + 1
    ev_net_changed = _ite_state(
        z3.And(s.stage != ST_IDLE, s.has_joined),
        (cur[0], cur[1], cur[2], cur[3], net_ser, cur[5], cur[6], cur[7], cur[8], cur[9], net_ser, cur[11], cur[12], cur[13]),
        cur,
    )

    # Event 9: retry_now()
    ev_retry_now = helper_retry_now(cur)

    # Event 10: timer(timer_id, serial)
    armed_val = z3.If(
        ev_timer_id == T_RETRY,
        s.armed[0],
        z3.If(
            ev_timer_id == T_NET,
            s.armed[1],
            z3.If(
                ev_timer_id == T_TOKEN,
                s.armed[2],
                z3.If(ev_timer_id == T_BUDGET, s.armed[3], s.armed[4]),
            ),
        ),
    )
    timer_valid = z3.And(
        ev_timer_id >= 0,
        ev_timer_id < 5,
        (ev_timer_serial != 0) if reject_zero_timer_serial else z3.BoolVal(True),
        armed_val == ev_timer_serial,
    )
    t_disarmed = (
        cur[0],
        cur[1],
        cur[2],
        z3.If(ev_timer_id == T_RETRY, z3.IntVal(0), s.armed[0]),
        z3.If(ev_timer_id == T_NET, z3.IntVal(0), s.armed[1]),
        z3.If(ev_timer_id == T_TOKEN, z3.IntVal(0), s.armed[2]),
        z3.If(ev_timer_id == T_BUDGET, z3.IntVal(0), s.armed[3]),
        z3.If(ev_timer_id == T_NOTICE, z3.IntVal(0), s.armed[4]),
        cur[8],
        cur[9],
        cur[10],
        cur[11],
        cur[12],
        cur[13],
    )
    t_dispatch = _ite_state(
        ev_timer_id == T_RETRY,
        helper_retry_now(t_disarmed),
        _ite_state(
            ev_timer_id == T_NET,
            _ite_state(s.stage == ST_UP, helper_start_resume(t_disarmed), helper_retry_now(t_disarmed)),
            _ite_state(
                ev_timer_id == T_TOKEN,
                helper_token_failed(t_disarmed),
                _ite_state(
                    ev_timer_id == T_BUDGET,
                    _ite_state(
                        z3.Or(s.stage == ST_WAITING_RESUME, s.stage == ST_RESUMING),
                        helper_rejoin(t_disarmed, z3.IntVal(REJOIN_SERVER)),
                        t_disarmed,
                    ),
                    t_disarmed,  # T_NOTICE only publishes UI phase
                ),
            ),
        ),
    )
    ev_timer = _ite_state(timer_valid, t_dispatch, cur)

    branches = [
        ev_join,
        ev_leave,
        ev_token,
        ev_connected,
        ev_disconnected,
        ev_force_end,
        ev_resume_req,
        ev_rejoin_req,
        ev_net_changed,
        ev_retry_now,
        ev_timer,
    ]
    nxt = branches[-1]
    for idx in range(len(branches) - 2, -1, -1):
        nxt = _ite_state(ev == idx, branches[idx], nxt)
    return nxt


def _reconnect_inductive_check(**kwargs) -> z3.Solver:
    s = z3.Solver()
    st = ReconnectState("s")
    st_next = ReconnectState("n")
    ev = z3.Int("ev")
    ev_req = z3.Int("ev_req")
    ev_access_ok = z3.Bool("ev_access_ok")
    ev_status_refused = z3.Bool("ev_status_refused")
    ev_status_4xx = z3.Bool("ev_status_4xx")
    ev_rejoin_reason = z3.Int("ev_rejoin_reason")
    ev_timer_id = z3.Int("ev_timer_id")
    ev_timer_serial = z3.Int("ev_timer_serial")

    s.add(ev >= 0, ev <= 10)
    s.add(ev_rejoin_reason >= 0, ev_rejoin_reason <= 2)
    s.add(ev_timer_id >= 0, ev_timer_id <= 4)
    s.add(_reconnect_invariant(st))

    nxt = _reconnect_step_tuple(
        st, ev, ev_req, ev_access_ok, ev_status_refused, ev_status_4xx, ev_rejoin_reason, ev_timer_id, ev_timer_serial, **kwargs
    )
    for lhs, rhs in zip(st_next.tuple_fields(), nxt):
        s.add(lhs == rhs)

    # Inductive preservation + never call migrate on a fresh (not yet joined) call
    never_migrate_before_join = z3.Implies(z3.Not(st.has_joined), z3.Not(st_next.called_migrate))
    # Bounded 401/403/404 refusal termination
    bounded_refusal = z3.Implies(
        z3.And(ev == 4, st.stage == ST_JOINING, ev_status_refused, st.refusals >= 1),
        st_next.stage == ST_IDLE,
    )
    # Zero timer serial cannot fire a disarmed timer
    zero_timer_inert = z3.Implies(
        z3.And(ev == 10, ev_timer_serial == 0),
        st_next.stage == st.stage,
    )

    s.add(z3.Not(z3.And(_reconnect_invariant(st_next), never_migrate_before_join, bounded_refusal, zero_timer_inert)))
    return s


def _reconnect_next_delay_check(clamp_index: bool = True) -> z3.Solver:
    s = z3.Solver()
    delays_len, attempts = z3.Ints("delays_len attempts")
    s.add(delays_len >= 1, attempts >= 0)
    idx = z3.If(attempts <= delays_len - 1, attempts, delays_len - 1) if clamp_index else attempts
    s.add(z3.Not(z3.And(idx >= 0, idx < delays_len)))
    return s


def _reconnect_base_case_check() -> z3.Solver:
    s = z3.Solver()
    st = ReconnectState("init")
    s.add(
        st.stage == ST_IDLE,
        st.has_joined == False,
        st.migrating == False,
        *[a == 0 for a in st.armed],
        st.attempts == 0,
        st.refusals == 0,
        st.serial == 0,
        st.request == 0,
    )
    s.add(z3.Not(_reconnect_invariant(st)))
    return s


def verify_reconnect() -> None:
    print("Reconnect state machine:")
    check_unsat("initial_state_satisfies_invariant", _reconnect_base_case_check())
    check_unsat("inductive_invariants_migration_and_refusal_termination", _reconnect_inductive_check())
    check_sat_mutant("end_missing_migrating_reset_real_bug", _reconnect_inductive_check(clear_migrating_in_end=False))
    check_sat_mutant("end_missing_timer_clear", _reconnect_inductive_check(clear_timers_in_end=False))
    check_sat_mutant("timer_missing_zero_serial_guard", _reconnect_inductive_check(reject_zero_timer_serial=False))
    check_unsat("next_delay_index_clamped", _reconnect_next_delay_check(True))
    check_sat_mutant("next_delay_unclamped_oob", _reconnect_next_delay_check(False))


# ---------------------------------------------------------------------------
# 2. FocusPolicy state machine (client/core/call/policy/focus.cpp)
# ---------------------------------------------------------------------------

# 3 canonical keys: 0 = self, 1 = peer A, 2 = peer B; -1 = NONE
KEY_NONE = -1
KEY_SELF = 0

F_NONE = 0
F_PARTICIPANT = 1
F_STREAM_LIVE = 2
F_STREAM_ENDED = 3

STR_OFF = 0
STR_LIVE = 1
STR_WATCHED = 2

W_SWITCH = 0
W_ADD = 1
W_PIN = 2
W_UNPIN = 3
W_LEAVE = 4


class FocusState:
    def __init__(self, prefix: str):
        self.present = [z3.Bool(f"{prefix}_pres_{i}") for i in range(3)]
        self.stream = [z3.Int(f"{prefix}_str_{i}") for i in range(3)]
        self.fkind = z3.Int(f"{prefix}_fkind")
        self.fkey = z3.Int(f"{prefix}_fkey")
        self.restore_enabled = z3.Bool(f"{prefix}_ren")
        self.restore_key = z3.Int(f"{prefix}_rkey")

    def tuple_fields(self):
        return (
            *self.present,
            *self.stream,
            self.fkind,
            self.fkey,
            self.restore_enabled,
            self.restore_key,
        )


def _focus_invariant(st: FocusState):
    fkey_present = z3.Or(*[z3.And(st.fkey == i, st.present[i]) for i in range(3)])
    streams_valid = z3.And(*[z3.And(st.stream[i] >= STR_OFF, st.stream[i] <= STR_WATCHED) for i in range(3)])
    return z3.And(
        streams_valid,
        st.fkind >= F_NONE,
        st.fkind <= F_STREAM_ENDED,
        st.restore_key >= KEY_NONE,
        st.restore_key <= 2,
        z3.Implies(st.fkind == F_NONE, st.fkey == KEY_NONE),
        z3.Implies(st.fkind != F_NONE, z3.And(fkey_present, st.restore_key == KEY_NONE)),
        z3.Implies(z3.Not(st.restore_enabled), st.restore_key == KEY_NONE),
        z3.Not(z3.And(st.fkind == F_STREAM_ENDED, st.fkey == KEY_SELF)),
        z3.Implies(
            z3.And(st.present[KEY_SELF], st.stream[KEY_SELF] == STR_OFF),
            z3.Not(z3.And(st.fkey == KEY_SELF, z3.Or(st.fkind == F_STREAM_LIVE, st.fkind == F_STREAM_ENDED))),
        ),
    )


def _focus_inductive_check(
    *,
    clear_focus_on_row_left: bool = True,
    clear_restore_on_disable: bool = True,
    forbid_self_ended_stream: bool = True,
    clear_restore_on_set_focus: bool = True,
) -> z3.Solver:
    s = z3.Solver()
    st = FocusState("s")
    nxt = FocusState("n")
    s.add(_focus_invariant(st))

    ev = z3.Int("ev")
    k = z3.Int("k")
    tile_is_stream = z3.Bool("tile_is_stream")
    new_stream = z3.Int("new_stream")
    flag = z3.Bool("flag")
    wchange = z3.Int("wchange")
    s.add(ev >= 0, ev <= 7, k >= 0, k <= 2, new_stream >= STR_OFF, new_stream <= STR_WATCHED, wchange >= W_SWITCH, wchange <= W_LEAVE)

    cur = st.tuple_fields()
    k_present = z3.If(k == 0, st.present[0], z3.If(k == 1, st.present[1], st.present[2]))
    k_stream = z3.If(k == 0, st.stream[0], z3.If(k == 1, st.stream[1], st.stream[2]))
    k_self = k == KEY_SELF

    def set_focus(t, fk, fkey):
        p0, p1, p2, s0, s1, s2, _, _, ren, rkey = t
        rk_new = z3.If(z3.And(fk != F_NONE, clear_restore_on_set_focus), z3.IntVal(KEY_NONE), rkey)
        return (p0, p1, p2, s0, s1, s2, fk, z3.If(fk == F_NONE, z3.IntVal(KEY_NONE), fkey), ren, rk_new)

    def focus_stream(t, key, is_self, row_str):
        on_off = _ite_state(
            z3.And(is_self, forbid_self_ended_stream),
            t,
            set_focus(t, z3.IntVal(F_STREAM_ENDED), key),
        )
        return _ite_state(
            row_str == STR_OFF,
            on_off,
            set_focus(t, z3.IntVal(F_STREAM_LIVE), key),
        )

    # Event 0: toggle(tile_is_stream, k)
    already_focused = z3.If(
        tile_is_stream,
        z3.And(z3.Or(st.fkind == F_STREAM_LIVE, st.fkind == F_STREAM_ENDED), st.fkey == k),
        z3.And(st.fkind == F_PARTICIPANT, st.fkey == k),
    )
    ev_toggle = _ite_state(
        z3.Not(k_present),
        cur,
        _ite_state(
            already_focused,
            set_focus(cur, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
            _ite_state(
                tile_is_stream,
                focus_stream(cur, k, k_self, k_stream),
                set_focus(cur, z3.IntVal(F_PARTICIPANT), k),
            ),
        ),
    )

    # Event 1: open_stream(k)
    ev_open = _ite_state(
        z3.Or(z3.Not(k_present), z3.And(st.fkind == F_STREAM_LIVE, st.fkey == k)),
        cur,
        focus_stream(cur, k, k_self, k_stream),
    )

    # Event 2: clear()
    ev_clear = (st.present[0], st.present[1], st.present[2], st.stream[0], st.stream[1], st.stream[2], z3.IntVal(F_NONE), z3.IntVal(KEY_NONE), st.restore_enabled, z3.IntVal(KEY_NONE))

    # Event 3: set_restore_stream_focus(flag)
    ev_set_restore = (
        st.present[0],
        st.present[1],
        st.present[2],
        st.stream[0],
        st.stream[1],
        st.stream[2],
        st.fkind,
        st.fkey,
        flag,
        z3.If(z3.And(z3.Not(flag), clear_restore_on_disable), z3.IntVal(KEY_NONE), st.restore_key),
    )

    # Event 4: row_updated(k, new_stream)
    before_stream = z3.If(k_present, k_stream, z3.IntVal(STR_OFF))
    upd_base = (
        z3.If(k == 0, z3.BoolVal(True), st.present[0]),
        z3.If(k == 1, z3.BoolVal(True), st.present[1]),
        z3.If(k == 2, z3.BoolVal(True), st.present[2]),
        z3.If(k == 0, new_stream, st.stream[0]),
        z3.If(k == 1, new_stream, st.stream[1]),
        z3.If(k == 2, new_stream, st.stream[2]),
        st.fkind,
        st.fkey,
        st.restore_enabled,
        st.restore_key,
    )
    restore_hit = z3.And(z3.Not(k_self), new_stream == STR_WATCHED, k == st.restore_key)
    on_stream_focus = z3.And(z3.Or(st.fkind == F_STREAM_LIVE, st.fkind == F_STREAM_ENDED), st.fkey == k)
    self_upd = _ite_state(new_stream == STR_OFF, set_focus(upd_base, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)), upd_base)
    remote_live_upd = _ite_state(
        new_stream == STR_OFF,
        set_focus(upd_base, z3.IntVal(F_STREAM_ENDED), k),
        _ite_state(
            z3.And(new_stream == STR_LIVE, before_stream == STR_WATCHED),
            set_focus(upd_base, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
            upd_base,
        ),
    )
    remote_ended_upd = _ite_state(
        new_stream == STR_OFF,
        upd_base,
        set_focus(upd_base, z3.IntVal(F_STREAM_LIVE), k),
    )
    remote_upd = _ite_state(st.fkind == F_STREAM_LIVE, remote_live_upd, remote_ended_upd)
    ev_row_upd = _ite_state(
        restore_hit,
        set_focus(upd_base, z3.IntVal(F_STREAM_LIVE), k),
        _ite_state(z3.Not(on_stream_focus), upd_base, _ite_state(k_self, self_upd, remote_upd)),
    )

    # Event 5: row_left(k)
    left_base = (
        z3.If(k == 0, z3.BoolVal(False), st.present[0]),
        z3.If(k == 1, z3.BoolVal(False), st.present[1]),
        z3.If(k == 2, z3.BoolVal(False), st.present[2]),
        st.stream[0],
        st.stream[1],
        st.stream[2],
        st.fkind,
        st.fkey,
        st.restore_enabled,
        st.restore_key,
    )
    save_restore = z3.And(
        st.restore_enabled,
        k_present,
        z3.Not(k_self),
        z3.Or(st.fkind == F_STREAM_LIVE, st.fkind == F_STREAM_ENDED),
    )
    left_with_rk = (
        left_base[0],
        left_base[1],
        left_base[2],
        left_base[3],
        left_base[4],
        left_base[5],
        left_base[6],
        left_base[7],
        left_base[8],
        z3.If(save_restore, k, st.restore_key),
    )
    ev_row_left = _ite_state(
        z3.And(st.fkind != F_NONE, st.fkey == k, clear_focus_on_row_left),
        set_focus(left_with_rk, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
        left_base,
    )

    # Event 6: watch_changed(k, wchange)
    wc_rk = z3.If(
        z3.Or(wchange == W_SWITCH, z3.And(wchange == W_LEAVE, st.restore_key == k)),
        z3.IntVal(KEY_NONE),
        st.restore_key,
    )
    wc_base = (*cur[:9], wc_rk)
    is_sf = z3.Or(st.fkind == F_STREAM_LIVE, st.fkind == F_STREAM_ENDED)
    ev_watch_changed = _ite_state(
        z3.Not(is_sf),
        wc_base,
        _ite_state(
            z3.And(wchange == W_SWITCH, st.fkey != k),
            set_focus(wc_base, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
            _ite_state(
                z3.And(wchange == W_LEAVE, st.fkey == k),
                set_focus(wc_base, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
                wc_base,
            ),
        ),
    )

    # Event 7: watch_rejected(k)
    wr_base = (*cur[:9], z3.If(st.restore_key == k, z3.IntVal(KEY_NONE), st.restore_key))
    ev_watch_rejected = _ite_state(
        z3.And(st.fkind == F_STREAM_LIVE, st.fkey == k),
        set_focus(wr_base, z3.IntVal(F_NONE), z3.IntVal(KEY_NONE)),
        wr_base,
    )

    branches = [ev_toggle, ev_open, ev_clear, ev_set_restore, ev_row_upd, ev_row_left, ev_watch_changed, ev_watch_rejected]
    res_t = branches[-1]
    for idx in range(len(branches) - 2, -1, -1):
        res_t = _ite_state(ev == idx, branches[idx], res_t)

    for lhs, rhs in zip(nxt.tuple_fields(), res_t):
        s.add(lhs == rhs)

    # Inductive invariant + key post-conditions
    post = z3.And(
        _focus_invariant(nxt),
        z3.Implies(ev == 5, nxt.fkey != k),
        z3.Implies(ev == 2, z3.And(nxt.fkind == F_NONE, nxt.restore_key == KEY_NONE)),
        z3.Implies(
            z3.And(ev == 6, wchange == W_LEAVE),
            z3.And(
                z3.Not(z3.And(z3.Or(nxt.fkind == F_STREAM_LIVE, nxt.fkind == F_STREAM_ENDED), nxt.fkey == k)),
                nxt.restore_key != k,
            ),
        ),
    )
    s.add(z3.Not(post))
    return s


def _focus_base_case_check() -> z3.Solver:
    s = z3.Solver()
    st = FocusState("init")
    s.add(
        *[p == False for p in st.present],
        *[r == STR_OFF for r in st.stream],
        st.fkind == F_NONE,
        st.fkey == KEY_NONE,
        st.restore_key == KEY_NONE,
    )
    s.add(z3.Not(_focus_invariant(st)))
    return s


def verify_focus_policy() -> None:
    print("FocusPolicy state machine:")
    check_unsat("initial_state_satisfies_invariant", _focus_base_case_check())
    check_unsat("inductive_invariants_and_no_dangling_focus", _focus_inductive_check())
    check_sat_mutant("row_left_missing_clear_focus", _focus_inductive_check(clear_focus_on_row_left=False))
    check_sat_mutant("disable_restore_keeps_stale_key", _focus_inductive_check(clear_restore_on_disable=False))
    check_sat_mutant("self_stream_off_enters_ended_focus", _focus_inductive_check(forbid_self_ended_stream=False))
    check_sat_mutant("set_focus_keeps_stale_restore_key", _focus_inductive_check(clear_restore_on_set_focus=False))


# ---------------------------------------------------------------------------
# 3. tile_controls (client/core/call/policy/tile_controls.cpp)
# ---------------------------------------------------------------------------

def _tile_controls_check(only_self_stop_sharing: bool = True) -> z3.Solver:
    s = z3.Solver()
    is_stream = z3.Bool("is_stream")
    is_self = z3.Bool("is_self")
    stream = z3.Int("stream")
    s.add(stream >= STR_OFF, stream <= STR_WATCHED)

    present = z3.If(is_stream, stream != STR_OFF, z3.BoolVal(True))
    stop_sharing = z3.And(is_stream, stream != STR_OFF, is_self if only_self_stop_sharing else z3.BoolVal(True))
    # Watch: 0=None, 1=Offer, 2=Leave
    watch = z3.If(
        z3.And(is_stream, z3.Not(is_self), stream == STR_LIVE),
        1,
        z3.If(z3.And(is_stream, z3.Not(is_self), stream == STR_WATCHED), 2, 0),
    )

    ok = z3.And(
        present == z3.Not(z3.And(is_stream, stream == STR_OFF)),
        stop_sharing == z3.And(is_stream, is_self, stream != STR_OFF),
        (watch != 0) == z3.And(is_stream, z3.Not(is_self), stream != STR_OFF),
        z3.Implies(is_self, watch == 0),
    )
    s.add(z3.Not(ok))
    return s


def verify_tile_controls() -> None:
    print("tile_controls:")
    check_unsat("tile_controls_permissions_and_presence", _tile_controls_check(True))
    check_sat_mutant("remote_peer_granted_stop_sharing", _tile_controls_check(False))


def main() -> int:
    verify_reconnect()
    verify_focus_policy()
    verify_tile_controls()
    print("All call policy Z3 proofs (UNSAT) and mutant refutations (SAT) passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
