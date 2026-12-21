# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

"""Every public C function is reachable from the C++ API, both Python packages and the Godot add-on.

The C API is the one surface every wrapper builds on, so a function the C headers declare but a
wrapper never calls is a feature that platform's integrators cannot use. Like
test_bindings_abi.py, this reads everything from source and needs no built library.
"""

import importlib.util
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
HEADERS = os.path.join(ROOT, "include", "scorbit_sdk")
GODOT_SOURCES = os.path.join(ROOT, "wrappers", "godot", "src")
PYTHON_PACKAGES = {
    "py3": os.path.join(ROOT, "wrappers", "python", "src", "scorbit"),
    "py27": os.path.join(ROOT, "wrappers", "python27", "src", "scorbit"),
}

# CTest runs this with -I, which leaves this directory off sys.path.
_spec = importlib.util.spec_from_file_location(
    "test_bindings_abi", os.path.join(HERE, "test_bindings_abi.py")
)
_abi = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_abi)

# A platform that deliberately does not use a C function, and why. A function a platform does
# use must not be listed for it: the entry would hide a later regression.
EXCEPTIONS = {
    "sb_event_player_has_info": {
        "cpp": "PlayerInfo::hasInfo() gives the same answer from the id the C++ API already reads",
    },
    "sb_upload_diagnostics": {
        "cpp": "superseded by sb_upload_diagnostics_ex",
        "py3": "superseded by sb_upload_diagnostics_ex",
        "py27": "superseded by sb_upload_diagnostics_ex",
        "godot": "superseded by sb_upload_diagnostics_ex",
    },
    "sb_config_set_signer": {
        "godot": "the SDK calls its signer synchronously on its own thread, which GDScript can't "
        "serve; the add-on authenticates with encrypted_key",
    },
    "sb_download_with_options": {"godot": "internal use"},
    "sb_self_update_in_progress": {
        "py3": "only a host that swaps its own macOS application bundle needs it",
        "py27": "only a host that swaps its own macOS application bundle needs it",
        "godot": "only a host that swaps its own macOS application bundle needs it",
    },
    "sb_self_update_blocked": {
        "py3": "only a host that swaps its own macOS application bundle needs it",
        "py27": "only a host that swaps its own macOS application bundle needs it",
        "godot": "only a host that swaps its own macOS application bundle needs it",
    },
    "sb_self_update_refusal": {
        "py3": "only a host that swaps its own macOS application bundle needs it",
        "py27": "only a host that swaps its own macOS application bundle needs it",
        "godot": "only a host that swaps its own macOS application bundle needs it",
    },
    "sb_report_competition_input_gap": {
        "py3": "physical cabinet extraction runs in scorbitd",
        "py27": "physical cabinet extraction runs in scorbitd",
        "godot": "physical cabinet extraction runs in scorbitd",
    },
}

# The Scorbitron device daemon's probe and self-update plumbing: no game calls these.
for _name in [
    "sb_config_add_probe_flash_probe",
    "sb_config_set_pbspkcomm_firmware_id",
    "sb_config_set_scorbitd_build",
    "sb_config_set_probe_firmware",
    "sb_config_set_probe_flash_nfc_trigger",
    "sb_config_set_scorbitd_platform_id",
    "sb_config_set_scorbitd_version",
    "sb_event_firmwares_list_received",
    "sb_event_hardware_probe_requested",
    "sb_event_live_dmd_requested",
    "sb_event_attract_document",
    "sb_event_lobby",
    "sb_event_session_players",
    "sb_event_session_player",
    "sb_event_probe_flash_requested",
    "sb_publish",
    "sb_event_scorbitd_update_received",
    "sb_event_scorbitd_updated",
    "sb_set_pbspkcomm_firmware_id",
    "sb_set_mapping_identity",
    "sb_set_probe_firmware",
    "sb_submit_hardware_probe_result",
    "sb_submit_probe_flash_result",
    "sb_submit_probe_flash_stage",
    "sb_config_add_prepare_step",
    "sb_event_prepare_run_requested",
    "sb_config_add_release_component",
    "sb_event_release_component",
    "sb_submit_prepare_step",
    "sb_recheck_release_track",
    "sb_event_support_logging",
    "sb_request_diagnostics_upload",
]:
    EXCEPTIONS.setdefault(_name, {})["godot"] = "Scorbitron device daemon plumbing"


# A competition goal Scorbit confirmed installed (SB-6437): the SDK starts and reports the
# attempt itself, so the event is only a notification, and not bound in the add-on yet.
for _name in [
    "sb_event_competition_goal",
    "sb_event_competition_goal_name",
]:
    EXCEPTIONS.setdefault(_name, {})["godot"] = "competition goals, not bound in the add-on yet"

# A game-over challenge reveal, opt-in for a game with its own display; not bound in the add-on yet.
EXCEPTIONS.setdefault("sb_event_challenge_reveal", {})["godot"] = (
    "challenge reveals, not bound in the add-on yet"
)


# A VPIN host's table mappings and machine switch: a Godot game is not a VPIN table host.
for _name in [
    "sb_config_set_vpin_table_mappings",
    "sb_event_machine_changed",
    "sb_get_table_mappings",
    "sb_get_venue_machine",
    "sb_match_table_mapping",
    "sb_refresh_table_mappings",
    "sb_switch_machine",
    "sb_table_match_error_attr",
    "sb_table_match_error_code",
    "sb_table_match_has_verdict",
    "sb_table_match_http_status",
    "sb_table_match_key_type",
    "sb_table_match_machine",
    "sb_table_match_machine_name",
    "sb_table_match_mapping_id",
    "sb_table_match_request_create",
    "sb_table_match_request_free",
    "sb_table_match_request_set_firmware_id",
    "sb_table_match_request_set_key",
    "sb_table_match_request_set_signature_unavailable",
    "sb_table_match_request_set_signatures_json",
    "sb_table_match_table_key",
    "sb_table_match_venuemachine",
    "sb_table_match_venuemachine_name",
    "sb_table_match_verdict_accepted_version",
    "sb_table_match_verdict_changed_procedure",
    "sb_table_match_verdict_changed_procedures_count",
    "sb_table_match_verdict_changed_section",
    "sb_table_match_verdict_changed_sections_count",
    "sb_table_match_verdict_status",
    "sb_table_mapping_key_type",
    "sb_table_mapping_table_key",
    "sb_table_mapping_venuemachine",
    "sb_table_mappings_count",
    "sb_table_mappings_etag",
    "sb_table_mappings_free",
    "sb_table_mappings_result",
    "sb_table_mappings_server_time",
]:
    EXCEPTIONS.setdefault(_name, {})["godot"] = "VPIN host plumbing"


# Connectivity evidence for a host daemon that reports "offline": not bound in the add-on yet.
for _name in [
    "sb_realtime_connected",
    "sb_rest_transport_failures",
    "sb_seconds_since_heartbeat_reply",
    "sb_seconds_since_rest_success",
]:
    EXCEPTIONS.setdefault(_name, {})["godot"] = "host connectivity, not bound in the add-on yet"


def strip_comments(text, line_comment):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S) if line_comment == "//" else text
    return re.sub(re.escape(line_comment) + r"[^\n]*", " ", text)


def used(names, text, prefix, suffix=""):
    """The subset of *names* that *text* uses, as ``<prefix><name>``: called, or passed on as a
    function (an accessor handed to a helper, a destroy function given to a smart pointer)."""
    return {n for n in names if re.search(prefix + re.escape(n) + r"\b" + suffix, text)}


def cpp_calls(names):
    # The C++ headers only include the C prototypes, so any sb_* name in them is a use.
    text = ""
    for name in sorted(os.listdir(HEADERS)):
        if name.endswith(".h") and not name.endswith("_c.h"):
            with open(os.path.join(HEADERS, name)) as f:
                text += strip_comments(f.read(), "//")
    return used(names, text, r"(?<![\w.])")


def godot_calls(names):
    # The add-on's C++ calls the C API through a table of the functions it loads
    # (sdk_loader.h), which names each one.
    text = ""
    for name in sorted(os.listdir(GODOT_SOURCES)):
        if name.endswith((".cpp", ".h")):
            with open(os.path.join(GODOT_SOURCES, name)) as f:
                text += strip_comments(f.read(), "//")
    return used(names, text, r"(?<![\w.])")


def python_calls(names, package):
    text = ""
    for name in sorted(os.listdir(package)):
        if name.endswith(".py"):
            with open(os.path.join(package, name)) as f:
                text += strip_comments(f.read(), "#")
    # Its ctypes declaration (_lib.<name>.argtypes / .restype) is not a use.
    return used(names, text, r"\b_lib\.", r"(?!\s*\.\s*(?:argtypes|restype)\b)")


class TestEveryPlatformReachesTheCApi(unittest.TestCase):
    def setUp(self):
        self.functions = set(_abi.c_prototypes())
        self.coverage = {"cpp": cpp_calls(self.functions), "godot": godot_calls(self.functions)}
        for platform, package in PYTHON_PACKAGES.items():
            self.coverage[platform] = python_calls(self.functions, package)

    def test_the_sources_are_read(self):
        # A parse that silently finds nothing would make every other check pass vacuously
        self.assertGreater(len(self.functions), 100)
        for platform, covered in self.coverage.items():
            with self.subTest(platform=platform):
                self.assertIn("sb_download", covered)
                # Godot uses fewest, about 98, by leaving out the device daemon's plumbing.
                self.assertGreater(len(covered), 90)

    def test_every_function_is_used_or_excepted(self):
        for platform, covered in sorted(self.coverage.items()):
            for name in sorted(self.functions - covered):
                with self.subTest(platform=platform, function=name):
                    self.assertIn(
                        platform,
                        EXCEPTIONS.get(name, {}),
                        "%s is declared in the C headers but %s never uses it; wrap it, or add "
                        "it to EXCEPTIONS with the reason" % (name, platform),
                    )

    def test_every_exception_is_still_needed(self):
        for name, platforms in sorted(EXCEPTIONS.items()):
            with self.subTest(function=name):
                self.assertIn(name, self.functions, "%s is no longer in the C headers" % name)
            for platform in sorted(platforms):
                with self.subTest(function=name, platform=platform):
                    self.assertNotIn(
                        name,
                        self.coverage[platform],
                        "%s now uses %s; drop its EXCEPTIONS entry" % (platform, name),
                    )


if __name__ == "__main__":
    unittest.main()
