# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

"""ABI-stable configuration wrapper.

Create a :class:`Config`, set its properties, then pass it to
:func:`scorbit.create_game_state`.  The config may be destroyed (or garbage
collected) after the game state has been created.
"""

import atexit
import sys
import traceback
from ctypes import POINTER, c_char_p, c_size_t, c_uint8, c_void_p

from ._bindings import (
    SB_DIGEST_LENGTH,
    SB_SIGNATURE_MAX_LENGTH,
    _lib,
    sb_event_callback_t,
    sb_load_key_callback_t,
    sb_save_key_callback_t,
    sb_signer_callback_t,
)
from .event import Event

# Global shutdown flag - checked by every callback trampoline so we never try
# to call back into Python while the interpreter is tearing down.
_shutting_down = False


def _on_shutdown():
    global _shutting_down
    _shutting_down = True


atexit.register(_on_shutdown)

# POINTER(c_char) Py3 accepts int for NUL.
_NUL_C_CHAR = 0


def _encode(s):
    # type: (str | None) -> bytes | None
    """Encode a Python string to UTF-8 bytes for C, or return None."""
    if s is None:
        return None
    if isinstance(s, bytes):
        return s
    return s.encode("utf-8")


class Config(object):
    """ABI-stable configuration for creating a game state.

    Example::

        config = scorbit.Config()
        config.set_provider("myprovider")
        config.set_machine_id(4419)
        config.set_game_code_version("1.0.0")
        config.set_encrypted_key(encrypted_key)
        config.set_event_callback(on_event)
        gs = scorbit.create_game_state(config)
    """

    def __init__(self):
        # type: () -> None
        self._handle = _lib.sb_config_create()
        # Must prevent GC of CFUNCTYPE instances for as long as C holds them.
        # These are transferred to the GameState that owns the config data.
        self._prevent_gc = []  # type: list

    @property
    def _as_parameter_(self):
        """Allow passing a Config directly to ctypes functions."""
        return self._handle

    def destroy(self):
        # type: () -> None
        """Free the underlying C config object.

        Called automatically when the Config is garbage collected, but may
        be called explicitly if desired.
        """
        if self._handle:
            _lib.sb_config_destroy(self._handle)
            self._handle = None

    def __del__(self):
        self.destroy()

    # ------------------------------------------------------------------
    # Required settings
    # ------------------------------------------------------------------

    def set_provider(self, provider):
        # type: (str) -> Config
        """Set the provider name (mandatory).

        Args:
            provider: e.g. ``"scorbitron"``, ``"vpin"``.
        """
        _lib.sb_config_set_provider(self._handle, _encode(provider))
        return self

    def set_machine_id(self, machine_id):
        # type: (int) -> Config
        """Set the Scorbit Machine ID (mandatory for manufacturers).

        Args:
            machine_id: e.g. ``4419``.
        """
        _lib.sb_config_set_machine_id(self._handle, machine_id)
        return self

    def set_game_code_version(self, version):
        # type: (str) -> Config
        """Set the game code version (mandatory).

        Args:
            version: e.g. ``"1.12.3"``.
        """
        _lib.sb_config_set_game_code_version(self._handle, _encode(version))
        return self

    # ------------------------------------------------------------------
    # Optional settings
    # ------------------------------------------------------------------

    def set_hostname(self, hostname):
        # type: (str) -> Config
        """Set the server hostname.

        Args:
            hostname: ``"production"`` (default), ``"staging"``, or a full URL.
        """
        _lib.sb_config_set_hostname(self._handle, _encode(hostname))
        return self

    def set_cf_hostname(self, hostname):
        # type: (str) -> Config
        """Set the Centrifugo server hostname."""
        _lib.sb_config_set_cf_hostname(self._handle, _encode(hostname))
        return self

    def set_heartbeat_host(self, host):
        # type: (str) -> Config
        """Set the heartbeat server hostname.

        Optional. Defaults to ``"heartbeat.scorbit.io"``. Intended for testing
        against a staging or local heartbeat server.
        """
        _lib.sb_config_set_heartbeat_host(self._handle, _encode(host))
        return self

    def set_heartbeat_port(self, port):
        # type: (int) -> Config
        """Set the heartbeat server UDP port.

        Optional. Pass ``0`` to use the default port 8443.

        Raises:
            ValueError: if ``port`` is outside 0-65535. ctypes would otherwise
                silently truncate it to 16 bits and point the heartbeat at the
                wrong port.
        """
        if not 0 <= port <= 65535:
            raise ValueError("heartbeat port must be between 0 and 65535, got %r" % (port,))
        _lib.sb_config_set_heartbeat_port(self._handle, port)
        return self

    def set_uuid(self, uuid):
        # type: (str) -> Config
        """Set the device UUID.

        If not set, the UUID is derived from the device's MAC address.
        """
        _lib.sb_config_set_uuid(self._handle, _encode(uuid))
        return self

    def set_serial_number(self, serial_number):
        # type: (int) -> Config
        """Set the device serial number. Set to ``0`` if unavailable."""
        _lib.sb_config_set_serial_number(self._handle, serial_number)
        return self

    def set_auto_download_player_pics(self, enable):
        # type: (bool) -> Config
        """Enable or disable automatic player picture downloads."""
        _lib.sb_config_set_auto_download_player_pics(self._handle, enable)
        return self

    def set_vpin_table_mappings(self, enabled):
        # type: (bool) -> Config
        """Enable or disable reading the VPIN table mappings (default disabled).

        See :meth:`GameState.table_mappings`. :meth:`GameState.switch_machine` works either way.
        """
        _lib.sb_config_set_vpin_table_mappings(self._handle, enabled)
        return self

    def set_data_dir(self, path):
        # type: (str) -> Config
        """Set a writable, persistent directory for SDK data.

        The achievements cache (the last definitions) is kept there across
        reboots. Defaults to a temporary directory.
        """
        _lib.sb_config_set_data_dir(self._handle, _encode(path))
        return self

    def set_achievement_artwork(self, artwork):
        # type: (AchievementArtwork) -> Config
        """Choose the artwork handed over with ``AchievementUnlocked``.

        DMD frames are downloaded ahead and kept in memory. An icon is
        downloaded when its unlock is granted, and the last few are kept.
        Nothing is downloaded with the default, ``AchievementArtwork.None_``.
        """
        _lib.sb_config_set_achievement_artwork(self._handle, int(artwork))
        return self

    def set_achievement_presentation(self, presentation):
        # type: (AchievementPresentation) -> Config
        """Choose when ``AchievementUnlocked`` is raised for an achievement the
        machine decided: once Scorbit grants it (the default), or at once with
        ``AchievementPresentation.Local``. See ``AchievementPresentation``.
        """
        _lib.sb_config_set_achievement_presentation(self._handle, int(presentation))
        return self

    def set_threads_priority(self, priority):
        # type: (int) -> Config
        """Nice / QOS for SDK background threads; ``0`` leaves scheduling unchanged (default)."""
        _lib.sb_config_set_threads_priority(self._handle, priority)
        return self

    def set_worker_thread_count(self, count):
        # type: (int) -> Config
        """Set how many threads the SDK uses for blocking work.

        These run HTTP requests, cryptography, downloads and archive extraction.
        Timers and the realtime connection have their own threads and are not
        affected. Optional, defaults to 4, clamped to 1-8. Use ``2`` on
        single-core hardware.
        """
        _lib.sb_config_set_worker_thread_count(self._handle, count)
        return self

    def set_score_features(self, features, version=1):
        # type: (list[str], int) -> Config
        """Set score features that identify what triggered a score increase.

        Args:
            features: List of feature names, e.g.
                ``["ramp", "left spinner", "right spinner"]``.
            version: Increment when new features are added in future releases.
        """
        encoded = [_encode(f) for f in features]
        arr = (c_char_p * len(encoded))(*encoded)
        _lib.sb_config_set_score_features(
            self._handle, arr, len(encoded), version
        )
        return self

    # ------------------------------------------------------------------
    # Authentication
    # ------------------------------------------------------------------

    def set_encrypted_key(self, encrypted_key):
        # type: (str) -> Config
        """Set the encrypted key for authentication (non-TPM machines).

        The key is generated with the ``encrypt_tool`` provided with the SDK.
        Either this or :meth:`set_signer` must be called before creating the
        game state.

        Args:
            encrypted_key: The encrypted private key string.
        """
        _lib.sb_config_set_encrypted_key(self._handle, _encode(encrypted_key))
        return self

    def set_signer(self, callback):
        # type: (...) -> Config
        """Set a TPM signer callback for authentication.

        The callback signature must be::

            def signer(digest: bytes) -> bytes:
                ...

        where *digest* is a 32-byte SHA-256 hash and the return value is the
        ECDSA P-256 signature (up to 72 bytes).

        Either this or :meth:`set_encrypted_key` must be called before
        creating the game state.
        """

        @sb_signer_callback_t
        def _trampoline(sig_buf, sig_len_ptr, digest_ptr, user_data):
            if _shutting_down:
                return -1
            try:
                digest_bytes = bytes(bytearray(digest_ptr[:SB_DIGEST_LENGTH]))
                sig = callback(digest_bytes)
                if not isinstance(sig, (bytes, bytearray)):
                    return -1
                length = min(len(sig), SB_SIGNATURE_MAX_LENGTH)
                for i in range(length):
                    sig_buf[i] = sig[i]
                sig_len_ptr[0] = length
                return 0
            except Exception:
                traceback.print_exc()
                return -1

        self._prevent_gc.append(_trampoline)
        _lib.sb_config_set_signer(self._handle, _trampoline, None)
        return self

    # ------------------------------------------------------------------
    # Event callback
    # ------------------------------------------------------------------

    def set_event_callback(self, callback):
        # type: (...) -> Config
        """Set the callback invoked when SDK events occur.

        The callback receives a single :class:`~scorbit.Event` argument::

            def on_event(event: scorbit.Event) -> None:
                if event.type == scorbit.EventType.GameStartRequested:
                    players = event.get_game_start_requested()
                    ...

        Note:
            The callback is invoked from a background thread.  The GIL is
            acquired automatically by ctypes, but you should use a lock if
            you share mutable state with the main thread.

            This must be set **before** creating the game state.
        """

        @sb_event_callback_t
        def _trampoline(event_ptr, user_data):
            if _shutting_down:
                return
            try:
                callback(Event(event_ptr))
            except Exception:
                traceback.print_exc()

        self._prevent_gc.append(_trampoline)
        _lib.sb_config_set_event_callback(self._handle, _trampoline, None)
        return self

    # ------------------------------------------------------------------
    # Key persistence callbacks
    # ------------------------------------------------------------------

    def set_save_key_callback(self, callback):
        # type: (...) -> Config
        """Set a callback the SDK calls when it needs to save a key.

        Callback signature::

            def save_key(key: str) -> None:
                ...

        Args:
            callback: Receives the key string to persist.
        """

        @sb_save_key_callback_t
        def _trampoline(key, user_data):
            if _shutting_down:
                return
            try:
                val = key
                if isinstance(val, bytes):
                    val = val.decode("utf-8", errors="replace")
                callback(val)
            except Exception:
                traceback.print_exc()

        self._prevent_gc.append(_trampoline)
        _lib.sb_config_set_save_key_callback(self._handle, _trampoline, None)
        return self

    def set_load_key_callback(self, callback):
        # type: (...) -> Config
        """Set a callback the SDK calls when it needs to load a saved key.

        Callback signature::

            def load_key() -> str:
                ...

        Return the key string, or an empty string / ``None`` if no key is
        stored.

        Args:
            callback: Called with no arguments; returns the key string.
        """

        @sb_load_key_callback_t
        def _trampoline(buffer, buffer_size, user_data):
            if _shutting_down:
                return 0
            try:
                result = callback()
                if result is None:
                    return 0
                encoded = _encode(result)
                if not encoded:
                    return 0
                length = len(encoded)
                if length + 1 > buffer_size:
                    return -1
                for i in range(length):
                    buffer[i] = encoded[i]
                buffer[length] = _NUL_C_CHAR
                return length
            except Exception:
                traceback.print_exc()
                return 0

        self._prevent_gc.append(_trampoline)
        _lib.sb_config_set_load_key_callback(self._handle, _trampoline, None)
        return self

    # ------------------------------------------------------------------
    # Internal / scorbitd
    # ------------------------------------------------------------------

    def set_scorbitd_version(self, version):
        # type: (str) -> Config
        _lib.sb_config_set_scorbitd_version(self._handle, _encode(version))
        return self

    def set_scorbitd_platform_id(self, platform_id):
        # type: (str) -> Config
        _lib.sb_config_set_scorbitd_platform_id(self._handle, _encode(platform_id))
        return self

    def set_game_firmware(self, firmware_id, version, serial):
        # type: (str, str, str) -> Config
        _lib.sb_config_set_game_firmware(
            self._handle, _encode(firmware_id), _encode(version), _encode(serial)
        )
        return self

    def set_pbspkcomm_firmware_id(self, firmware_id):
        # type: (str) -> Config
        _lib.sb_config_set_pbspkcomm_firmware_id(self._handle, _encode(firmware_id))
        return self

    def set_scorbitd_build(self, commit, dirty):
        # type: (str, bool) -> Config
        _lib.sb_config_set_scorbitd_build(self._handle, _encode(commit), bool(dirty))
        return self

    def set_lan_discovery(self, enabled):
        # type: (bool) -> Config
        """Whether the SDK answers LAN discovery requests; on by default."""
        _lib.sb_config_set_lan_discovery(self._handle, bool(enabled))
        return self

    def set_probe_firmware(
        self, probe, present, timestamp_utc=0, uid=0, boot_reason=0, watchdog_count=0
    ):
        # type: (str, bool, int, int, int, int) -> Config
        _lib.sb_config_set_probe_firmware(
            self._handle, _encode(probe), bool(present), timestamp_utc, uid,
            boot_reason, watchdog_count
        )
        return self

    def add_probe_flash_probe(self, probe):
        # type: (str) -> Config
        """Internal use: a probe ("cpu", "dmd" or "link") the host flashes itself."""
        _lib.sb_config_add_probe_flash_probe(self._handle, _encode(probe))
        return self

    def set_probe_flash_nfc_trigger(self, triggers):
        # type: (bool) -> Config
        """Deprecated, no effect: the SDK flashes the NFC pad itself."""
        _lib.sb_config_set_probe_flash_nfc_trigger(self._handle, bool(triggers))
        return self

    def add_prepare_step(self, name):
        # type: (str) -> Config
        """Internal use: a Prepare step the host performs, e.g. "device_assess"."""
        _lib.sb_config_add_prepare_step(self._handle, _encode(name))
        return self

    def add_release_component(self, key):
        # type: (str) -> Config
        """Internal use: a release track key the host installs itself; see ``ReleaseComponent``.

        "sdk" and "scorbitd" are reserved (the SDK updates those itself) and are ignored.
        """
        _lib.sb_config_add_release_component(self._handle, _encode(key))
        return self

    def set_machine_title(self, title):
        # type: (str) -> Config
        _lib.sb_config_set_machine_title(self._handle, _encode(title))
        return self

    def set_extra_fingerprint(self, extra):
        # type: (str) -> Config
        _lib.sb_config_set_extra_fingerprint(self._handle, _encode(extra))
        return self
