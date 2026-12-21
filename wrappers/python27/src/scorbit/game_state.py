# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

"""Game state wrapper - the main entry point for interacting with the SDK.

Use :func:`create_game_state` to obtain a :class:`GameState` instance.
The object supports the context-manager protocol for automatic cleanup::

    with scorbit.create_game_state(config) as gs:
        gs.set_game_started(scorbit.GameStartOrigin.StartButton)
        gs.set_score(1, 42000)
        gs.commit()
"""

from __future__ import absolute_import

import itertools
import json
import threading
import traceback
import weakref
import warnings
from ctypes import create_string_buffer
from ctypes import POINTER, byref, c_bool, c_char_p, c_int, c_int64, c_size_t, c_uint8, c_uint64

from ._bindings import (
    _lib,
    sb_buffer_callback_t,
    sb_http_header_t,
    sb_http_status_callback_t,
    sb_leaderboard_callback_t,
    sb_publish_callback_t,
    sb_recheck_callback_t,
    sb_switch_machine_callback_t,
    sb_string_callback_t,
    sb_table_match_callback_t,
)
from ._enums import (
    AuthStatus,
    Error,
    GameStartOrigin,
    LeaderboardPeriod,
    LeaderboardScope,
    PublishResult,
    RecheckResult,
    SwitchMachineResult,
    TableMappingsResult,
    TableMatchResult,
    LeaderboardVpinFilter,
)
from . import config as _config_mod
from .config import Config, _encode, _text_types
from ._types import LeaderboardEntry, LeaderboardPlayer, LeaderboardResult
from ._types import SignatureVerdict, TableMapping, TableMappings, TableMatch


def _header_array(headers):
    """*headers* as the C ``(const sb_http_header_t *, size_t)`` pair.

    *headers* is a mapping or an iterable of ``(name, value)`` pairs. A string is
    taken as the ``Accept`` content type, as this argument was before it took headers.
    """
    if not headers:
        return None, 0
    if isinstance(headers, (bytes,) + _text_types):
        headers = [("Accept", headers)]
    elif hasattr(headers, "items"):
        headers = list(headers.items())
    else:
        headers = list(headers)
    array = (sb_http_header_t * len(headers))()
    for i, (name, value) in enumerate(headers):
        # ctypes would store anything else in a char* field as a raw address
        strings = (bytes,) + _text_types
        if not isinstance(name, strings) or not isinstance(value, strings):
            raise TypeError("header names and values must be strings, got %r: %r" % (name, value))
        array[i].name = _encode(name)
        array[i].value = _encode(value)
    return array, len(headers)


def _download_headers(headers, content_type, callback):
    """*headers*, or the deprecated ``content_type`` keyword the argument had before."""
    if callback is None:
        raise TypeError("callback is required")
    if content_type is None:
        return headers
    if headers is not None:
        raise TypeError("pass headers or content_type, not both")
    warnings.warn(
        "content_type is deprecated; pass headers, e.g. {\"Accept\": ...}",
        DeprecationWarning,
        stacklevel=3,
    )
    return content_type


class GameState(object):
    """Wraps the native ``sb_game_handle_t`` opaque handle.

    Modification methods (``set_score``, ``add_mode``, etc.) stage changes
    locally.  Call :meth:`commit` to push them to the cloud.

    Warning:
        If the game is not active, all modification calls and ``commit()``
        are silently ignored by the C SDK.
    """

    def __init__(self, handle, config):
        # type: (int, Config) -> None
        self._handle = handle
        self._config = config
        self._async_callbacks = []  # type: list
        # One trampoline for every publish: per-call ones would pile up at frame rates.
        self._publish_callbacks = {}  # type: dict
        self._publish_lock = threading.Lock()
        self._publish_ids = itertools.count(1)
        # Weak, so the trampoline does not keep this object (which has __del__) alive.
        owner = weakref.ref(self)

        def _on_publish(result, code, user_data):
            game_state = owner()
            if game_state is not None:
                game_state._on_publish_result(result, code, user_data)

        self._publish_trampoline = sb_publish_callback_t(_on_publish)

    # ------------------------------------------------------------------
    # Context manager
    # ------------------------------------------------------------------

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.destroy()
        return False

    # ------------------------------------------------------------------
    # Lifecycle
    # ------------------------------------------------------------------

    def destroy(self):
        # type: () -> None
        """Destroy the game state and release all resources.

        Safe to call multiple times.  Also called automatically when used
        as a context manager or when garbage collected.
        """
        if self._handle:
            _lib.sb_destroy_game_state(self._handle)
            self._handle = None
            # Teardown suppresses the results of publishes still in flight.
            with self._publish_lock:
                self._publish_callbacks.clear()

    def __del__(self):
        self.destroy()

    # ------------------------------------------------------------------
    # Game flow
    # ------------------------------------------------------------------

    def set_game_started(self, origin):
        # type: (int) -> None
        """Mark the game as started.

        Resets the game state: active player becomes Player 1 with score 0,
        current ball is set to 1.  Has no effect if a game is already active.

        After calling this, you must call :meth:`commit` to notify the cloud.

        Args:
            origin: How the game was started.  See :class:`GameStartOrigin`.
        """
        _lib.sb_set_game_started(self._handle, int(origin))

    def set_game_finished(self):
        # type: () -> None
        """Mark the game as finished.

        This automatically commits.  No further score/mode changes are
        accepted after this call.
        """
        _lib.sb_set_game_finished(self._handle)

    def set_current_ball(self, ball):
        # type: (int) -> None
        """Set the current ball number (1--9)."""
        _lib.sb_set_current_ball(self._handle, ball)

    def set_active_player(self, player):
        # type: (int) -> None
        """Set the active player (1--9).

        If the player does not yet exist, it is created with score 0.
        """
        _lib.sb_set_active_player(self._handle, player)

    def set_score(self, player, score, feature=0):
        # type: (int, int, int) -> None
        """Set a player's score.

        Args:
            player: Player number (1--9).
            score: The new score.
            feature: Optional score-feature index (0 = none).
        """
        _lib.sb_set_score(self._handle, player, score, feature)

    # ------------------------------------------------------------------
    # Modes
    # ------------------------------------------------------------------

    def add_mode(self, mode):
        # type: (str) -> None
        """Add a mode to the active mode list.

        Args:
            mode: e.g. ``"MB:Multiball"``.  Duplicates are ignored.
        """
        _lib.sb_add_mode(self._handle, _encode(mode))

    def add_mode_expiring(self, mode, duration_seconds=3):
        # type: (str, int) -> None
        """Add a mode that auto-expires after *duration_seconds*.

        Duration rules: ``0`` is normalised to ``3``; values above ``10``
        are clamped to ``10``.  The recommended default is ``3``.
        """
        _lib.sb_add_mode_expiring(self._handle, _encode(mode), duration_seconds)

    def set_mode_completed(self, mode):
        # type: (str) -> None
        """Mark a mode as completed (achieved, finished, beaten).

        Unlike :meth:`add_mode`, which tells what is happening right now,
        this reports a one-shot event: what the player accomplished.  It is
        meant to be used by achievements.

        A completed mode is not a regular mode: it is not added to the
        active mode list, it is not affected by :meth:`remove_mode` or
        :meth:`clear_modes`, and it is not published as a current game
        mode.  It is recorded in the game session history, in the
        ``completed_modes`` column, next to the ``game_modes`` column which
        holds the active modes.

        Being an event and not a state, it is reported only in the update
        which follows the call and is not repeated in the subsequent ones.
        Marking a mode as completed makes the game state changed, so the
        next :meth:`commit` sends an update even if nothing else changed.

        Args:
            mode: e.g. ``"NA:The Tale of the Forty Thieves"``.
        """
        _lib.sb_set_mode_completed(self._handle, _encode(mode))

    def add_game_event(self, name, value):
        """Add *value* to the named game event register.

        A game event is a named 64-bit counter the game accumulates:
        spinner spins, ramps, targets hit.  Game events are matched against
        achievement conditions (e.g. "10,000 spins, for life").  Like
        :meth:`set_mode_completed` it is one-shot: recorded in the update
        which follows the call only.

        Args:
            name: e.g. ``"spins"``. It must not be empty and must not contain
                ``;``, ``=``, ``,``, ``"`` or a newline; such a call is ignored.
            value: The amount to add; it may be negative.
        """
        _lib.sb_add_game_event(self._handle, _encode(name), value)

    def remove_mode(self, mode):
        # type: (str) -> None
        """Remove a mode from the active list (no-op if absent)."""
        _lib.sb_remove_mode(self._handle, _encode(mode))

    def clear_modes(self):
        # type: () -> None
        """Remove all modes."""
        _lib.sb_clear_modes(self._handle)

    # ------------------------------------------------------------------
    # Commit
    # ------------------------------------------------------------------

    def commit(self):
        # type: () -> None
        """Push all staged changes to the cloud.

        Call this at the end of each game-loop cycle.  If nothing has
        changed since the last commit, this is a no-op.
        """
        _lib.sb_commit(self._handle)

    # ------------------------------------------------------------------
    # Status (properties)
    # ------------------------------------------------------------------

    @property
    def status(self):
        # type: () -> AuthStatus
        """Current authentication / pairing status."""
        return AuthStatus(_lib.sb_get_status(self._handle))

    # Connectivity evidence: polled by a host that reports "offline" before the next token
    # refresh would change status. Cheap and non-blocking.

    def request_diagnostics_upload(self):
        # type: () -> bool
        """Ask for a diagnostics upload from the device itself.

        Raises the same ``DiagnosticsUploadRequested`` event a Scorbit request raises
        (recordings not included); answer it with :meth:`upload_diagnostics` and no
        request generation. At most one request is accepted every 5 minutes; returns
        False, raising nothing, when refused.
        """
        return bool(_lib.sb_request_diagnostics_upload(self._handle))

    @property
    def realtime_connected(self):
        # type: () -> bool
        """True only while the realtime (Centrifugo) connection is up."""
        return bool(_lib.sb_realtime_connected(self._handle))

    @property
    def seconds_since_rest_success(self):
        # type: () -> int
        """Seconds since the last REST 2xx/304 answer, or -1 if none yet."""
        return int(_lib.sb_seconds_since_rest_success(self._handle))

    @property
    def rest_transport_failures(self):
        # type: () -> int
        """REST attempts with no HTTP response since the last success.

        Any HTTP status (401 and 5xx included) neither counts nor resets it.
        """
        return int(_lib.sb_rest_transport_failures(self._handle))

    @property
    def seconds_since_heartbeat_reply(self):
        # type: () -> int
        """Seconds since the last heartbeat reply, or -1 if none yet; keeps counting after a stop."""
        return int(_lib.sb_seconds_since_heartbeat_reply(self._handle))

    @property
    def machine_uuid(self):
        # type: () -> str
        """The machine UUID (derived from MAC if not set explicitly)."""
        raw = _lib.sb_get_machine_uuid(self._handle)
        if raw and isinstance(raw, bytes):
            return raw.decode("utf-8", "replace")
        return raw or ""

    @property
    def machine_serial(self):
        # type: () -> int
        """The machine serial number (uint64, same as TPM / device info)."""
        return _lib.sb_get_machine_serial(self._handle)

    @property
    def pair_deeplink(self):
        # type: () -> str
        """Pairing deeplink URL (empty if not yet authenticated/paired)."""
        raw = _lib.sb_get_pair_deeplink(self._handle)
        if raw and isinstance(raw, bytes):
            return raw.decode("utf-8", "replace")
        return raw or ""

    # ------------------------------------------------------------------
    # Async requests with callbacks
    # ------------------------------------------------------------------

    def _make_string_cb(self, callback):
        """Wrap a Python ``(error, reply)`` callback in a C trampoline."""

        @sb_string_callback_t
        def _trampoline(error_code, reply, user_data):
            if _config_mod._shutting_down:
                return
            try:
                reply_str = reply
                if isinstance(reply_str, bytes):
                    reply_str = reply_str.decode("utf-8", "replace")
                callback(Error(error_code), reply_str or "")
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        return _trampoline

    def _make_http_status_cb(self, callback):
        """Wrap a Python ``(error, http_status, reply)`` callback in a C trampoline."""

        @sb_http_status_callback_t
        def _trampoline(error_code, http_status, reply, user_data):
            if _config_mod._shutting_down:
                return
            try:
                reply_str = reply
                if isinstance(reply_str, bytes):
                    # Positional, not errors=: Python 2's str.decode takes no keyword
                    # arguments, and here bytes is str so every reply reaches this branch.
                    reply_str = reply_str.decode("utf-8", "replace")
                callback(Error(error_code), http_status, reply_str or "")
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        return _trampoline

    def _make_buffer_cb(self, callback):
        """Wrap a Python ``(error, data_bytes)`` callback in a C trampoline."""

        @sb_buffer_callback_t
        def _trampoline(error_code, data, size, user_data):
            if _config_mod._shutting_down:
                return
            try:
                buf = bytes(bytearray(data[:size])) if size else b""
                callback(Error(error_code), buf)
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        return _trampoline

    @staticmethod
    def _decode_c_string(raw):
        # type: (object) -> str
        if isinstance(raw, bytes):
            return raw.decode("utf-8", "replace")
        return raw or ""

    def _leaderboard_from_handle(self, leaderboard):
        # type: (int) -> LeaderboardResult
        count = int(_lib.sb_leaderboard_entries_count(leaderboard))
        entries = []

        for index in range(count):
            player = LeaderboardPlayer()
            entry = LeaderboardEntry(player=player)

            value_u64 = c_uint64()
            value_i64 = c_int64()
            value_i = c_int()
            value_b = c_bool()
            value_s = c_char_p()

            if _lib.sb_leaderboard_entry_id(leaderboard, index, byref(value_u64)):
                entry.id = int(value_u64.value)
            if _lib.sb_leaderboard_entry_rank(leaderboard, index, byref(value_i)):
                entry.rank = int(value_i.value)
            if _lib.sb_leaderboard_entry_high_score(leaderboard, index, byref(value_i64)):
                entry.high_score = int(value_i64.value)
            if _lib.sb_leaderboard_entry_image(leaderboard, index, byref(value_s)):
                entry.image = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_reaction_count(leaderboard, index, byref(value_i)):
                entry.reaction_count = int(value_i.value)
            if _lib.sb_leaderboard_entry_score_count(leaderboard, index, byref(value_i)):
                entry.score_count = int(value_i.value)
            if _lib.sb_leaderboard_entry_is_nfc_verified(leaderboard, index, byref(value_b)):
                entry.is_nfc_verified = bool(value_b.value)
            if _lib.sb_leaderboard_entry_is_verified(leaderboard, index, byref(value_b)):
                entry.is_verified = bool(value_b.value)
            if _lib.sb_leaderboard_entry_is_vpin(leaderboard, index, byref(value_b)):
                entry.is_vpin = bool(value_b.value)
            if _lib.sb_leaderboard_entry_created(leaderboard, index, byref(value_s)):
                entry.created = self._decode_c_string(value_s.value)

            if _lib.sb_leaderboard_entry_player_id(leaderboard, index, byref(value_s)):
                player.id = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_player_username(leaderboard, index, byref(value_s)):
                player.username = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_player_display_name(leaderboard, index, byref(value_s)):
                player.display_name = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_player_initials(leaderboard, index, byref(value_s)):
                player.initials = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_player_avatar(leaderboard, index, byref(value_s)):
                player.avatar = self._decode_c_string(value_s.value)
            if _lib.sb_leaderboard_entry_player_follower_count(leaderboard, index, byref(value_i)):
                player.follower_count = int(value_i.value)
            if _lib.sb_leaderboard_entry_player_following_count(leaderboard, index, byref(value_i)):
                player.following_count = int(value_i.value)
            if _lib.sb_leaderboard_entry_player_last_login(leaderboard, index, byref(value_s)):
                player.last_login = self._decode_c_string(value_s.value)

            entries.append(entry)

        return LeaderboardResult(entries)

    def _make_leaderboard_cb(self, callback):
        """Wrap a Python ``(error, leaderboard)`` callback in a C trampoline."""

        @sb_leaderboard_callback_t
        def _trampoline(error_code, leaderboard, user_data):
            try:
                if _config_mod._shutting_down:
                    return
                result = self._leaderboard_from_handle(leaderboard) if leaderboard else LeaderboardResult()
                callback(Error(error_code), result)
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        return _trampoline

    # ------------------------------------------------------------------
    # VPIN table mappings and machine switch
    # ------------------------------------------------------------------

    def table_mappings(self):
        # type: () -> TableMappings
        """A copy of the VPIN table mappings the SDK holds.

        Read only when :meth:`Config.set_vpin_table_mappings` enabled it. A
        ``TableMappingsUpdated`` event follows every change of the list or result.
        """
        handle = _lib.sb_get_table_mappings(self._handle)
        if not handle:
            return TableMappings()
        try:
            mappings = []
            for index in range(int(_lib.sb_table_mappings_count(handle))):
                mappings.append(
                    TableMapping(
                        self._decode_c_string(_lib.sb_table_mapping_key_type(handle, index)),
                        self._decode_c_string(_lib.sb_table_mapping_table_key(handle, index)),
                        self._decode_c_string(_lib.sb_table_mapping_venuemachine(handle, index)),
                    )
                )
            return TableMappings(
                TableMappingsResult(_lib.sb_table_mappings_result(handle)),
                self._decode_c_string(_lib.sb_table_mappings_etag(handle)),
                self._decode_c_string(_lib.sb_table_mappings_server_time(handle)),
                mappings,
            )
        finally:
            _lib.sb_table_mappings_free(handle)

    def refresh_table_mappings(self):
        # type: () -> None
        """Re-read the VPIN table mappings now, without blocking."""
        _lib.sb_refresh_table_mappings(self._handle)

    def venue_machine(self):
        # type: () -> str
        """The current VenueMachine uuid, ``""`` when unpaired.

        Not :attr:`machine_uuid`, which is the device's own uuid.
        """
        size = int(_lib.sb_get_venue_machine(self._handle, None, 0))
        if size == 0:
            return ""
        buf = create_string_buffer(size + 1)
        _lib.sb_get_venue_machine(self._handle, buf, size + 1)
        return self._decode_c_string(buf.value)

    def switch_machine(self, venue_machine, callback):
        # type: (str, ...) -> None
        """Move this VPIN device to another of its owner's VPIN machines.

        Refused with ``GameActive`` while a game is active, ``Busy`` while another
        switch runs and ``NotAuthenticated`` before the device has a session.
        Otherwise the callback runs after the ``MachineChanged`` event.

        Args:
            venue_machine: The target VenueMachine uuid.
            callback: ``(result: SwitchMachineResult, venue_machine: str) -> None``,
                called once on an SDK thread.
        """

        @sb_switch_machine_callback_t
        def _trampoline(result, venuemachine, user_data):
            if _config_mod._shutting_down:
                return
            try:
                callback(SwitchMachineResult(result), self._decode_c_string(venuemachine))
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        _lib.sb_switch_machine(self._handle, _encode(venue_machine), _trampoline, None)

    def match_table_mapping(self, key_type, table_key, **kwargs):
        # type: (str, str, ...) -> None
        """Ask the server which VPIN machine a table maps to, without blocking.

        A lookup only: one request per call, no retries, no switch and no event.
        Refused with ``Invalid``, without sending, when both *signatures* and
        *signature_unavailable* are given or *signatures* is not a non-empty
        list. A call before authentication waits for it.

        Keyword-only, as in the Python 3 package:

        Args:
            key_type: The key type, e.g. ``"rom"``, ``"script_id"`` or ``"signature"``.
            table_key: The table key of that type.
            firmware_id: Sent with the key when given.
            signatures: The table's signatures, a list, serialised to JSON once.
                Anything else serialises to something other than an array, which
                is refused with ``Invalid``.
            signature_unavailable: Why the table has no signatures, a code.
            callback: ``(result, match) -> None``, required, called once on an SDK
                thread with a :class:`TableMatchResult` and a :class:`TableMatch`.
        """
        firmware_id = kwargs.pop("firmware_id", None)
        signatures = kwargs.pop("signatures", None)
        signature_unavailable = kwargs.pop("signature_unavailable", None)
        if "callback" not in kwargs:
            raise TypeError("match_table_mapping() requires the keyword argument 'callback'")
        callback = kwargs.pop("callback")
        if kwargs:
            raise TypeError(
                "match_table_mapping() got an unexpected keyword argument '{0}'".format(
                    sorted(kwargs)[0]
                )
            )
        if signatures is not None:
            signatures = json.dumps(signatures)

        @sb_table_match_callback_t
        def _trampoline(result, match, user_data):
            if _config_mod._shutting_down:
                return
            try:
                callback(TableMatchResult(result), self._table_match_from_handle(match))
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        request = _lib.sb_table_match_request_create()
        try:
            _lib.sb_table_match_request_set_key(request, _encode(key_type), _encode(table_key))
            if firmware_id:
                _lib.sb_table_match_request_set_firmware_id(request, _encode(firmware_id))
            if signatures is not None:
                _lib.sb_table_match_request_set_signatures_json(request, _encode(signatures))
            if signature_unavailable is not None:
                _lib.sb_table_match_request_set_signature_unavailable(
                    request, _encode(signature_unavailable)
                )
            _lib.sb_match_table_mapping(self._handle, request, _trampoline, None)
        finally:
            _lib.sb_table_match_request_free(request)

    def _table_match_from_handle(self, match):
        # type: (int) -> TableMatch
        """Copies the answer, which is valid only during the callback."""
        decode = self._decode_c_string
        verdict = None
        if _lib.sb_table_match_has_verdict(match):
            sections = int(_lib.sb_table_match_verdict_changed_sections_count(match))
            procedures = int(_lib.sb_table_match_verdict_changed_procedures_count(match))
            verdict = SignatureVerdict(
                decode(_lib.sb_table_match_verdict_status(match)),
                decode(_lib.sb_table_match_verdict_accepted_version(match)),
                [decode(_lib.sb_table_match_verdict_changed_section(match, i))
                 for i in range(sections)],
                [decode(_lib.sb_table_match_verdict_changed_procedure(match, i))
                 for i in range(procedures)],
            )
        return TableMatch(
            int(_lib.sb_table_match_http_status(match)),
            decode(_lib.sb_table_match_error_code(match)),
            decode(_lib.sb_table_match_error_attr(match)),
            decode(_lib.sb_table_match_key_type(match)),
            decode(_lib.sb_table_match_table_key(match)),
            decode(_lib.sb_table_match_mapping_id(match)),
            decode(_lib.sb_table_match_venuemachine(match)),
            decode(_lib.sb_table_match_venuemachine_name(match)),
            decode(_lib.sb_table_match_machine(match)),
            decode(_lib.sb_table_match_machine_name(match)),
            verdict,
        )

    def request_top_scores(self, scope, period, since, vpin_filter, callback):
        # type: (int, int, object, int, ...) -> None
        """Fetch leaderboard scores asynchronously.

        Args:
            scope: :class:`LeaderboardScope` or integer value selecting
                machine vs variant vs game leaderboard.
            period: :class:`LeaderboardPeriod` or integer value selecting
                the backend time bucket.
            since: Optional UTC ISO-8601 lower-bound time filter. When set,
                the backend ignores *period*.
            vpin_filter: :class:`LeaderboardVpinFilter` or integer value
                selecting whether virtual pinball scores are included.
            callback: ``(error, leaderboard) -> None``.
        """
        cb = self._make_leaderboard_cb(callback)
        _lib.sb_request_top_scores(
            self._handle,
            int(scope),
            int(period),
            _encode(since) if since else None,
            int(vpin_filter),
            cb,
            None,
        )

    def request_pair_code(self, callback):
        # type: (...) -> None
        """Request a 6-character pairing short code.

        Args:
            callback: ``(error, code) -> None``.
        """
        cb = self._make_string_cb(callback)
        _lib.sb_request_pair_code(self._handle, cb, None)

    def request_unpair(self, callback):
        # type: (...) -> None
        """Request to unpair the device.

        Args:
            callback: ``(error, reply) -> None``.
        """
        cb = self._make_string_cb(callback)
        _lib.sb_request_unpair(self._handle, cb, None)

    # ------------------------------------------------------------------
    # Capabilities / Credits
    # ------------------------------------------------------------------

    def set_capabilities(self, capabilities):
        # type: (int) -> None
        """Set device capabilities (bitwise OR of :class:`Capability` flags)."""
        _lib.sb_set_capabilities(self._handle, capabilities)

    def set_credits_dropped(self, credits, transaction, success):
        # type: (int, str, bool) -> None
        """Notify the cloud that credits were dropped.

        Call this after handling a ``CreditsAddRequested`` event.

        Args:
            credits: Number of credits dropped.
            transaction: Transaction ID from the event.
            success: Whether the drop succeeded.
        """
        _lib.sb_set_credits_dropped(
            self._handle, credits, _encode(transaction), success
        )

    def set_credits_status(self, free_play, credits, max_credits, pricing=""):
        # type: (bool, int, int, str) -> None
        """Report current credits status.

        Call when ``CreditsStatusRequested`` is received or whenever the
        credit count changes.

        Args:
            free_play: True if the machine is in free-play mode.
            credits: Current credit count.
            max_credits: Maximum credits the machine accepts.
            pricing: Reserved for future use (pass ``""``).
        """
        _lib.sb_set_credits_status(
            self._handle, free_play, credits, max_credits, _encode(pricing)
        )

    # ------------------------------------------------------------------
    # Downloads
    # ------------------------------------------------------------------

    def download(self, url, filename, headers=None, callback=None, content_type=None):
        # type: (str, str, ..., ...) -> None
        """Download a file to local storage asynchronously.

        Args:
            url: Source URL.
            filename: Local path to save to.
            headers: Extra request headers, as a dict or ``(name, value)`` pairs;
                ``None`` or empty for none. A string is sent as ``Accept``.
                ``content_type=`` is still accepted in its place, deprecated.
            callback: ``(error, result) -> None``.
        """
        array, count = _header_array(_download_headers(headers, content_type, callback))
        cb = self._make_string_cb(callback)
        _lib.sb_download(
            self._handle,
            _encode(url),
            _encode(filename),
            array,
            count,
            cb,
            None,
        )

    def download_with_options(self, url, filename, options=None, headers=None, callback=None):
        # type: (str, str, ..., ..., ...) -> None
        """Internal use. :meth:`download` under limits.

        Args:
            url: Source URL.
            filename: Local path to save to.
            options: A dict (sent as JSON) or a JSON string; ``None`` or empty
                means none, and the download is exactly :meth:`download`. Keys:
                ``max_bytes`` (the most bytes the body may have), ``redirect``
                (``"follow"``, ``"none"`` or ``"hosts"``) and ``redirect_hosts``
                (host names, for ``"hosts"``). A broken limit ends the download
                with ``Error.LimitExceeded``; an unknown key refuses it with
                ``Error.Unknown`` before anything is sent.
            headers: Extra request headers, as for :meth:`download`.
            callback: ``(error, result) -> None``; with options the
                result also gives the final URL.
        """
        if callback is None:
            raise TypeError("callback is required")
        if isinstance(options, dict):
            options = json.dumps(options) if options else None
        array, count = _header_array(headers)
        cb = self._make_string_cb(callback)
        _lib.sb_download_with_options(
            self._handle,
            _encode(url),
            _encode(filename),
            array,
            count,
            _encode(options) if options else None,
            cb,
            None,
        )

    def download_buffer(self, url, reserve_buffer_size, headers=None, callback=None,
                        content_type=None):
        # type: (str, int, ..., ...) -> None
        """Download data into memory asynchronously.

        Args:
            url: Source URL.
            reserve_buffer_size: Initial buffer size hint.
            headers: Extra request headers, as a dict or ``(name, value)`` pairs;
                ``None`` or empty for none. A string is sent as ``Accept``.
                ``content_type=`` is still accepted in its place, deprecated.
            callback: ``(error, data) -> None``.
        """
        array, count = _header_array(_download_headers(headers, content_type, callback))
        cb = self._make_buffer_cb(callback)
        _lib.sb_download_buffer(
            self._handle,
            _encode(url),
            reserve_buffer_size,
            array,
            count,
            cb,
            None,
        )

    # ------------------------------------------------------------------
    # Diagnostics
    # ------------------------------------------------------------------

    def upload_diagnostics(self, log_paths=None, recording_paths=None, log_string="",
                           request_generation=None):
        # type: (list, list, str, int) -> None
        """Upload diagnostics (logs, recordings, arbitrary text) to the API.

        The SDK enforces limits: max 5 log files (each <= 10 MB), max 2
        recordings (each <= 20 MB), log string truncated to 10 MB.

        When the upload completes, a ``DiagnosticsUploaded`` event is fired.

        Args:
            log_paths: List of file paths to log files.
            recording_paths: List of file paths to recording files.
            log_string: Arbitrary log text to include.
            request_generation: The generation this upload answers, or None when
                there is no such request. When None the field is omitted entirely
                -- the SDK never invents a value.
        """
        log_list = log_paths or []
        rec_list = recording_paths or []

        log_arr = (c_char_p * len(log_list))(
            *[_encode(p) for p in log_list]
        ) if log_list else None
        rec_arr = (c_char_p * len(rec_list))(
            *[_encode(p) for p in rec_list]
        ) if rec_list else None

        gen_ptr = byref(c_uint64(request_generation)) \
            if request_generation is not None else None

        _lib.sb_upload_diagnostics_ex(
            self._handle,
            log_arr, len(log_list),
            rec_arr, len(rec_list),
            _encode(log_string or ""),
            gen_ptr,
        )

    def report_device_state(self, type, version, installed=True, log=None, callback=None):
        # type: (str, str, bool, str, ...) -> None
        """Report a typed piece of device state to the API.

        The SDK does not interpret ``type`` or ``version``: any type the API
        understands can be reported, and ``version`` is sent verbatim as a JSON
        string. A blank ``version`` is sent as ``"version": ""`` rather than
        omitted -- that is how a caller withdraws an earlier report.

        The SDK does not retry a 4xx or 5xx, with one exception: a 401 is
        answered by re-authenticating and trying again, because the SDK owns
        authentication. Callers must not add a retry of their own; a re-send
        should be a fresh report of current state, not a retry of a failed
        message.

        Args:
            type: The update type, e.g. ``"sdk"``. Passed through unchanged.
            version: The version being reported. Empty withdraws a prior report.
            installed: Whether the reported item is installed.
            log: Optional log text to attach, or None to omit the field.
            callback: ``(error: Error, http_status: int, reply: str) -> None``.
                ``http_status`` is 0 when no HTTP response was received.
        """
        cb = self._make_http_status_cb(callback) if callback else sb_http_status_callback_t()
        _lib.sb_report_device_state(
            self._handle,
            _encode(type),
            _encode(version),
            bool(installed),
            _encode(log) if log is not None else None,
            cb,
            None,
        )

    # ------------------------------------------------------------------
    # Internal / scorbitd
    # ------------------------------------------------------------------

    def request_pair_machine(self, machine_uuid, owner_uuid, callback):
        # type: (str, str, ...) -> None
        cb = self._make_string_cb(callback)
        _lib.sb_game_request_pair_machine(
            self._handle, _encode(machine_uuid), _encode(owner_uuid), cb, None
        )

    def set_probe_firmware(
        self, probe, present, timestamp_utc=0, uid=0, boot_reason=0, watchdog_count=0
    ):
        # type: (str, bool, int, int, int, int) -> None
        _lib.sb_set_probe_firmware(
            self._handle, _encode(probe), bool(present), timestamp_utc, uid,
            boot_reason, watchdog_count
        )

    def set_pbspkcomm_firmware_id(self, firmware_id):
        # type: (str) -> None
        _lib.sb_set_pbspkcomm_firmware_id(self._handle, _encode(firmware_id))

    def set_mapping_identity(self, cpu_map_sha256, dmd_pattern_sha256):
        # type: (str | None, str | None) -> None
        _lib.sb_set_mapping_identity(
            self._handle, _encode(cpu_map_sha256), _encode(dmd_pattern_sha256)
        )

    def submit_hardware_probe_result(self, run_id, result_json, callback=None):
        # type: (str, str, ...) -> None
        """POST a hardware probe result (serialized JSON object, sent verbatim).

        Nothing is sent for an invalid ``run_id`` or a ``result_json`` that is
        not a JSON object; the callback then gets ``Error.Unknown`` and status 0.
        The SDK retries only transport failures and a 401; any further retry
        policy is the caller's, and the API accepts an identical resubmission.

        Args:
            run_id: The run id from ``Event.get_hardware_probe_requested``.
            result_json: The serialized result object.
            callback: ``(error: Error, http_status: int, reply: str) -> None``.
                ``http_status`` is 0 when no HTTP response was received.
        """
        cb = self._make_http_status_cb(callback) if callback else sb_http_status_callback_t()
        _lib.sb_submit_hardware_probe_result(
            self._handle, _encode(run_id), _encode(result_json), cb, None
        )

    def submit_probe_flash_stage(self, run_id, stage_json, callback=None):
        # type: (str, str, ...) -> None
        """Internal use: POST a probe flash stage once; "at" is added when missing."""
        cb = self._make_http_status_cb(callback) if callback else sb_http_status_callback_t()
        _lib.sb_submit_probe_flash_stage(
            self._handle, _encode(run_id), _encode(stage_json), cb, None
        )

    def submit_probe_flash_result(self, run_id, result_json, callback=None):
        # type: (str, str, ...) -> None
        """Internal use: POST a probe flash result, resent with backoff until final.

        Ends the unit's running flash. 2xx and 409 are final; see
        ``sb_submit_probe_flash_result``.
        """
        cb = self._make_http_status_cb(callback) if callback else sb_http_status_callback_t()
        _lib.sb_submit_probe_flash_result(
            self._handle, _encode(run_id), _encode(result_json), cb, None
        )

    def submit_prepare_step(self, run_id, step_json, callback=None):
        # type: (str, str, ...) -> None
        """Internal use: POST a Prepare step result, resent until the run's deadline.

        2xx and 409 are final; see ``sb_submit_prepare_step``.
        """
        cb = self._make_http_status_cb(callback) if callback else sb_http_status_callback_t()
        _lib.sb_submit_prepare_step(self._handle, _encode(run_id), _encode(step_json), cb, None)

    def recheck_release_track(self, callback=None):
        # type: (...) -> None
        """Internal use: re-read the release track now and update from it.

        Args:
            callback: Optional ``(result: RecheckResult, detail: str) -> None``, called once
                on an SDK thread; see ``sb_recheck_release_track``.
        """
        if callback is None:
            _lib.sb_recheck_release_track(self._handle, sb_recheck_callback_t(), None)
            return

        @sb_recheck_callback_t
        def _trampoline(result, detail, user_data):
            if _config_mod._shutting_down:
                return
            try:
                text = detail
                if isinstance(text, bytes):
                    # Positional: Python 2's str.decode takes no keyword arguments
                    text = text.decode("utf-8", "replace")
                callback(RecheckResult(result), text or "")
            except Exception:
                traceback.print_exc()

        self._async_callbacks.append(_trampoline)
        _lib.sb_recheck_release_track(self._handle, _trampoline, None)

    def publish(self, channel, json_data, callback=None):
        # type: (str, str, ...) -> None
        """Internal use: publish ``json_data`` to ``channel`` on the realtime connection.

        For the live display requested by a ``LiveDmdRequested`` event. Never retried;
        see ``sb_publish``.

        Args:
            channel: The channel, e.g. from :meth:`Event.get_live_dmd_requested`.
            json_data: The publication, as JSON text (at most 48 KB).
            callback: Optional ``(result: PublishResult, code: int) -> None``, called at
                most once on an SDK thread; ``code`` is the server's error code when
                refused, else 0.
        """
        if callback is None:
            _lib.sb_publish(
                self._handle, _encode(channel), _encode(json_data), sb_publish_callback_t(), None
            )
            return
        with self._publish_lock:
            key = next(self._publish_ids)
            self._publish_callbacks[key] = callback
        _lib.sb_publish(
            self._handle, _encode(channel), _encode(json_data), self._publish_trampoline, key
        )

    def _on_publish_result(self, result, code, user_data):
        with self._publish_lock:
            callback = self._publish_callbacks.pop(user_data, None)
        if callback is None or _config_mod._shutting_down:
            return
        try:
            callback(PublishResult(result), code)
        except Exception:
            traceback.print_exc()


def create_game_state(config):
    # type: (Config) -> GameState
    """Create a :class:`GameState` from a fully-configured :class:`Config`.

    The config **must** have at least:

    * ``set_provider(...)``
    * ``set_machine_id(...)``
    * ``set_game_code_version(...)``
    * ``set_encrypted_key(...)`` **or** ``set_signer(...)``

    Args:
        config: A :class:`Config` instance.

    Returns:
        A new :class:`GameState` instance.

    Raises:
        RuntimeError: If the C SDK returns a null handle.

    Example::

        config = scorbit.Config()
        config.set_provider("myprovider")
        config.set_machine_id(4419)
        config.set_game_code_version("1.0.0")
        config.set_encrypted_key(key)

        with scorbit.create_game_state(config) as gs:
            ...
    """
    handle = _lib.sb_create_game_state(config._handle)
    if not handle:
        raise RuntimeError(
            "Failed to create game state. Check that the Config has "
            "provider, machine_id, game_code_version, and authentication "
            "(encrypted_key or signer) set."
        )
    return GameState(handle, config)
