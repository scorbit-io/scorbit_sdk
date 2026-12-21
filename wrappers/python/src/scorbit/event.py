# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

"""Event wrapper - provides Pythonic access to SDK event data.

An :class:`Event` instance is only valid during the event callback invocation.
Do **not** store it for later use; extract the data you need inside the callback.
"""

from ctypes import POINTER, byref, c_bool, c_char_p, c_int, c_int64, c_size_t, c_uint, c_uint8

from ._bindings import _lib
from ._enums import EventType
from ._types import (
    AchievementUnlock,
    BundlePrice,
    CompetitionGoal,
    PlayerInfo,
    PricingInfo,
    SessionPlayer,
    SessionPlayers,
)


class Event(object):
    """Wraps a native ``sb_event_t`` pointer received in an event callback.

    Helper methods return the parsed value directly, or ``None`` when the
    event type does not match (instead of the ``(success, value)`` tuple
    used by the pybind11 wrapper).
    """

    __slots__ = ("_ptr",)

    def __init__(self, ptr):
        self._ptr = ptr

    # ------------------------------------------------------------------
    # Core
    # ------------------------------------------------------------------

    @property
    def type(self):
        # type: () -> EventType
        """The event type."""
        return EventType(_lib.sb_event_type(self._ptr))

    # ------------------------------------------------------------------
    # Game start
    # ------------------------------------------------------------------

    def get_game_start_requested(self):
        # type: () -> int | None
        """Parse a ``GameStartRequested`` event.

        Returns:
            The number of requested players, or ``None`` if the event type
            does not match.
        """
        count = c_int(0)
        if _lib.sb_event_game_start_requested(self._ptr, byref(count)):
            return count.value
        return None

    # ------------------------------------------------------------------
    # Credits
    # ------------------------------------------------------------------

    def get_credits_add_requested(self):
        # type: () -> tuple[int, str] | None
        """Parse a ``CreditsAddRequested`` event.

        Returns:
            A ``(credits, transaction)`` tuple, or ``None`` if the event type
            does not match.
        """
        credits = c_int(0)
        transaction = c_char_p()
        if _lib.sb_event_credits_add_requested(
            self._ptr, byref(credits), byref(transaction)
        ):
            tx_str = transaction.value
            if isinstance(tx_str, bytes):
                tx_str = tx_str.decode("utf-8", errors="replace")
            return credits.value, (tx_str or "")
        return None

    # ------------------------------------------------------------------
    # Pricing
    # ------------------------------------------------------------------

    def _get_pricing_str(self, func):
        # type: (...) -> str
        out = c_char_p()
        if func(self._ptr, byref(out)):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return ""

    def _get_bundle_str(self, func, index):
        # type: (...) -> str
        out = c_char_p()
        if func(self._ptr, c_int(index), byref(out)):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return ""

    def get_pricing_received(self):
        # type: () -> PricingInfo | None
        """Parse a ``PricingReceived`` event.

        Returns:
            A :class:`PricingInfo` object, or ``None`` if the event type
            does not match.
        """
        free_play = c_bool(False)
        if not _lib.sb_event_pricing_free_play(self._ptr, byref(free_play)):
            return None

        payments_enabled = c_bool(False)
        _lib.sb_event_pricing_payments_enabled(self._ptr, byref(payments_enabled))

        credit_price = self._get_pricing_str(_lib.sb_event_pricing_credit_price)
        credit_regular = self._get_pricing_str(_lib.sb_event_pricing_credit_regular_price)
        credit_sale = self._get_pricing_str(_lib.sb_event_pricing_credit_sale_price)

        count = c_int(0)
        _lib.sb_event_pricing_bundles_count(self._ptr, byref(count))
        bundles = []
        for i in range(count.value):
            credits = c_int(0)
            _lib.sb_event_pricing_bundle_credits(self._ptr, c_int(i), byref(credits))
            bundles.append(BundlePrice(
                credits=credits.value,
                price=self._get_bundle_str(_lib.sb_event_pricing_bundle_price, i),
                regular_price=self._get_bundle_str(_lib.sb_event_pricing_bundle_regular_price, i),
                sale_price=self._get_bundle_str(_lib.sb_event_pricing_bundle_sale_price, i),
            ))

        return PricingInfo(
            free_play=bool(free_play.value),
            payments_enabled=bool(payments_enabled.value),
            credit_price=credit_price,
            credit_regular_price=credit_regular,
            credit_sale_price=credit_sale,
            bundles=bundles,
        )

    # ------------------------------------------------------------------
    # Pairing
    # ------------------------------------------------------------------

    def get_pairing_status_changed(self):
        # type: () -> bool | None
        """Parse a ``PairingStatusChanged`` event.

        Returns:
            ``True`` if the device is now paired, ``False`` if unpaired,
            or ``None`` if the event type does not match.
        """
        is_paired = c_bool(False)
        if _lib.sb_event_pairing_status_changed(self._ptr, byref(is_paired)):
            return bool(is_paired.value)
        return None

    def get_machine_changed(self):
        """Parse a ``MachineChanged`` event.

        Returns:
            The new VenueMachine uuid, or ``None`` if the event type does not match.
            ``TableMappingsUpdated`` carries no payload: call
            :meth:`GameState.table_mappings` instead.
        """
        venuemachine = c_char_p()
        if _lib.sb_event_machine_changed(self._ptr, byref(venuemachine)):
            raw = venuemachine.value
            if isinstance(raw, bytes):
                return raw.decode("utf-8", "replace")
            return raw or ""
        return None

    # ------------------------------------------------------------------
    # Config
    # ------------------------------------------------------------------

    def get_config_received(self):
        # type: () -> str | None
        """Extract the config JSON string from a ``ConfigReceived`` event.

        Returns:
            The config JSON string, or ``None`` if the event type does not
            match.
        """
        config_json = c_char_p()
        if _lib.sb_event_config_received(self._ptr, byref(config_json)):
            val = config_json.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return None

    # ------------------------------------------------------------------
    # Players
    # ------------------------------------------------------------------

    def _get_str(self, func, player):
        # type: (...) -> str
        out = c_char_p()
        if func(self._ptr, c_uint(player), byref(out)):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return ""

    def _build_player_info(self, player):
        # type: (int) -> PlayerInfo
        has = c_bool(False)
        _lib.sb_event_player_has_info(self._ptr, c_uint(player), byref(has))
        return PlayerInfo(
            id=self._get_str(_lib.sb_event_player_id, player),
            preferred_name=self._get_str(_lib.sb_event_player_preferred_name, player),
            name=self._get_str(_lib.sb_event_player_name, player),
            initials=self._get_str(_lib.sb_event_player_initials, player),
            picture_url=self._get_str(_lib.sb_event_player_picture_url, player),
            claim_deeplink=self._get_str(_lib.sb_event_player_claim_deeplink, player),
            has_info=bool(has.value),
        )

    def get_players_updated(self):
        # type: () -> dict[int, PlayerInfo] | None
        """Parse a ``PlayersUpdated`` event.

        Returns:
            A dict mapping 1-based player numbers to :class:`PlayerInfo`
            objects, or ``None`` if the event type does not match.
        """
        count = c_int(0)
        if not _lib.sb_event_players_updated(self._ptr, byref(count)):
            return None
        players = {}
        for p in range(1, count.value + 1):
            players[p] = self._build_player_info(p)
        return players

    def get_player_picture_ready(self):
        # type: () -> tuple[int, bytes] | None
        """Parse a ``PlayerPictureReady`` event.

        Returns:
            A ``(player_number, picture_bytes)`` tuple, or ``None`` if the
            event type does not match.
        """
        player = c_uint(0)
        data = POINTER(c_uint8)()
        size = c_size_t(0)
        if _lib.sb_event_player_picture_ready(
            self._ptr, byref(player), byref(data), byref(size)
        ):
            pic = bytes(bytearray(data[: size.value])) if size.value else b""
            return player.value, pic
        return None

    # ------------------------------------------------------------------
    # Achievements
    # ------------------------------------------------------------------

    def get_achievement_unlocked(self):
        # type: () -> AchievementUnlock | None
        """Parse an ``AchievementUnlocked`` event.

        Raised once Scorbit granted the achievement, so it can be presented
        at once.

        Returns:
            An :class:`AchievementUnlock`, or ``None`` if the event type does
            not match.
        """
        key = c_char_p()
        player = c_uint(0)
        if not _lib.sb_event_achievement_unlocked(self._ptr, byref(key), byref(player)):
            return None

        def text(getter):
            out = c_char_p()
            getter(self._ptr, byref(out))
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""

        data = POINTER(c_uint8)()
        size = c_size_t(0)
        artwork = b""
        if _lib.sb_event_achievement_artwork(self._ptr, byref(data), byref(size)) and size.value:
            artwork = bytes(bytearray(data[: size.value]))

        name = text(_lib.sb_event_achievement_name)
        description = text(_lib.sb_event_achievement_description)
        raw_key = key.value
        if isinstance(raw_key, bytes):
            raw_key = raw_key.decode("utf-8", errors="replace")
        return AchievementUnlock(raw_key or "", int(player.value), name, description, artwork)

    # ------------------------------------------------------------------
    # Competitions
    # ------------------------------------------------------------------

    def get_competition_goal(self):
        # type: () -> CompetitionGoal | None
        """Parse a ``CompetitionGoalReceived`` event.

        Returns:
            A :class:`CompetitionGoal`, or ``None`` if the event type does not
            match.
        """
        attempt = c_char_p()
        player = c_char_p()
        position = c_int(0)
        if not _lib.sb_event_competition_goal(
            self._ptr, byref(attempt), byref(player), byref(position)
        ):
            return None
        name = c_char_p()
        _lib.sb_event_competition_goal_name(self._ptr, byref(name))

        def text(out):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""

        return CompetitionGoal(text(attempt), text(player), int(position.value), text(name))

    # ------------------------------------------------------------------
    # Internal / scorbitd events
    # ------------------------------------------------------------------

    def get_scorbitd_update_received(self):
        # type: () -> str | None
        """Extract the update JSON from a ``ScorbitdUpdateReceived`` event."""
        out = c_char_p()
        if _lib.sb_event_scorbitd_update_received(self._ptr, byref(out)):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return None

    def get_scorbitd_updated(self):
        # type: () -> tuple[str, str] | None
        """Extract version and executable path from a ``ScorbitdUpdated`` event."""
        version = c_char_p()
        exe_path = c_char_p()
        if _lib.sb_event_scorbitd_updated(
            self._ptr, byref(version), byref(exe_path)
        ):
            v = version.value
            e = exe_path.value
            if isinstance(v, bytes):
                v = v.decode("utf-8", errors="replace")
            if isinstance(e, bytes):
                e = e.decode("utf-8", errors="replace")
            return (v or ""), (e or "")
        return None

    def get_firmwares_list_received(self):
        # type: () -> str | None
        """Extract firmwares list JSON from a ``FirmwaresListReceived`` event."""
        out = c_char_p()
        if _lib.sb_event_firmwares_list_received(self._ptr, byref(out)):
            val = out.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return val or ""
        return None

    def get_hardware_probe_requested(self):
        # type: () -> tuple[str, bool] | None
        """Extract ``(run_id, force_re_detect)`` from a ``HardwareProbeRequested`` event."""
        run_id = c_char_p()
        force = c_bool(False)
        if _lib.sb_event_hardware_probe_requested(self._ptr, byref(run_id), byref(force)):
            val = run_id.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return (val or ""), bool(force.value)
        return None

    def get_probe_flash_requested(self):
        # type: () -> tuple[str, str] | None
        """Extract ``(run_id, request_json)`` from a ``ProbeFlashRequested`` event."""
        run_id = c_char_p()
        request = c_char_p()
        if _lib.sb_event_probe_flash_requested(self._ptr, byref(run_id), byref(request)):
            vals = []
            for raw in (run_id.value, request.value):
                if isinstance(raw, bytes):
                    raw = raw.decode("utf-8", errors="replace")
                vals.append(raw or "")
            return vals[0], vals[1]
        return None

    def get_prepare_run_requested(self):
        # type: () -> tuple[str, str] | None
        """Internal use: ``(run_id, request_json)`` from a ``PrepareRunRequested`` event."""
        run_id = c_char_p()
        request = c_char_p()
        if _lib.sb_event_prepare_run_requested(self._ptr, byref(run_id), byref(request)):
            vals = []
            for raw in (run_id.value, request.value):
                if isinstance(raw, bytes):
                    raw = raw.decode("utf-8", errors="replace")
                vals.append(raw or "")
            return vals[0], vals[1]
        return None

    def get_release_component(self):
        # type: () -> tuple[str, str] | None
        """Internal use: ``(key, component_json)`` from a ``ReleaseComponent`` event.

        ``component_json`` is the key's object as the server sent it, or "" when the release track
        has none for this key (nothing to install, not "remove").
        """
        key = c_char_p()
        component = c_char_p()
        if _lib.sb_event_release_component(self._ptr, byref(key), byref(component)):
            vals = []
            for raw in (key.value, component.value):
                if isinstance(raw, bytes):
                    raw = raw.decode("utf-8", errors="replace")
                vals.append(raw or "")
            return vals[0], vals[1]
        return None

    def get_support_logging(self):
        # type: () -> tuple[bool, int] | None
        """Extract ``(enabled, until)`` from a ``SupportLoggingChanged`` event.

        ``until`` is when support logging ends, in wall-clock Unix seconds, or 0 when
        off. The same state can arrive again; switch off yourself once ``until`` passes.
        """
        enabled = c_bool(False)
        until = c_int64(0)
        if _lib.sb_event_support_logging(self._ptr, byref(enabled), byref(until)):
            return bool(enabled.value), int(until.value)
        return None

    def get_live_dmd_requested(self):
        # type: () -> tuple[str, int] | None
        """Extract ``(channel, until)`` from a ``LiveDmdRequested`` event.

        Publish the display to ``channel`` with :meth:`GameState.publish` until
        ``until`` (wall-clock Unix seconds); each new event replaces both.
        """
        channel = c_char_p()
        until = c_int64(0)
        if _lib.sb_event_live_dmd_requested(self._ptr, byref(channel), byref(until)):
            val = channel.value
            if isinstance(val, bytes):
                val = val.decode("utf-8", errors="replace")
            return (val or ""), int(until.value)
        return None

    def _venue_machine_document(self, getter):
        # type: (object) -> tuple[str, str] | None
        venue_machine = c_char_p()
        doc = c_char_p()
        if not getter(self._ptr, byref(venue_machine), byref(doc)):
            return None
        vals = []
        for raw in (venue_machine.value, doc.value):
            if isinstance(raw, bytes):
                raw = raw.decode("utf-8", errors="replace")
            vals.append(raw or "")
        return vals[0], vals[1]

    def get_attract_document(self):
        # type: () -> tuple[str, str] | None
        """Extract ``(venue_machine, json)`` from an ``AttractDocumentReceived`` event.

        ``json`` is the whole publication on the machine's ``attract:`` channel,
        unparsed by the SDK (re-serialized, so not necessarily byte for byte).
        Ignore a document whose ``venue_machine`` is not the current one.
        """
        return self._venue_machine_document(_lib.sb_event_attract_document)

    def get_lobby(self):
        # type: () -> tuple[str, str] | None
        """Extract ``(venue_machine, json)`` from a ``LobbyReceived`` event.

        ``json`` is the whole publication on the machine's ``lobby:`` channel,
        unparsed by the SDK; a cleared lobby has an empty payload.
        """
        return self._venue_machine_document(_lib.sb_event_lobby)

    def get_challenge_reveal(self):
        # type: () -> tuple[str, str] | None
        """Extract ``(venue_machine, json)`` from a ``ChallengeRevealReceived`` event.

        ``json`` is the whole ``solo.reveal`` publication on the machine's control
        channel, unparsed by the SDK; see ``sb_event_challenge_reveal`` for its
        payload and when to show it.
        """
        return self._venue_machine_document(_lib.sb_event_challenge_reveal)

    def get_session_players(self):
        # type: () -> SessionPlayers | None
        """Parse a ``SessionPlayersChanged`` event.

        Returns:
            A :class:`SessionPlayers`, or ``None`` if the event type does not
            match.
        """
        venue_machine = c_char_p()
        uuid = c_char_p()
        is_first = c_bool(False)
        game_active = c_bool(False)
        count = c_int(0)
        if not _lib.sb_event_session_players(
            self._ptr,
            byref(venue_machine),
            byref(uuid),
            byref(is_first),
            byref(game_active),
            byref(count),
        ):
            return None

        def text(ptr):
            raw = ptr.value
            if isinstance(raw, bytes):
                raw = raw.decode("utf-8", errors="replace")
            return raw or ""

        players = []
        for position in range(1, int(count.value) + 1):
            claimed = c_bool(False)
            player_id = c_char_p()
            display_name = c_char_p()
            if _lib.sb_event_session_player(
                self._ptr, position, byref(claimed), byref(player_id), byref(display_name)
            ):
                players.append(
                    SessionPlayer(position, bool(claimed.value), text(player_id), text(display_name))
                )
        return SessionPlayers(
            text(venue_machine),
            text(uuid),
            bool(is_first.value),
            bool(game_active.value),
            players,
        )

    # ------------------------------------------------------------------
    # Diagnostics
    # ------------------------------------------------------------------

    def get_diagnostics_upload_requested(self):
        # type: () -> bool | None
        """Parse a ``DiagnosticsUploadRequested`` event.

        Returns:
            ``True`` if recordings should be included, ``False`` otherwise,
            or ``None`` if the event type does not match.
        """
        include_recordings = c_bool(False)
        if _lib.sb_event_diagnostics_upload_requested(
            self._ptr, byref(include_recordings)
        ):
            return bool(include_recordings.value)
        return None

    def get_diagnostics_uploaded(self):
        # type: () -> bool | None
        """Parse a ``DiagnosticsUploaded`` event.

        Returns:
            ``True`` if the upload succeeded, ``False`` otherwise,
            or ``None`` if the event type does not match.
        """
        success = c_bool(False)
        if _lib.sb_event_diagnostics_uploaded(self._ptr, byref(success)):
            return bool(success.value)
        return None
