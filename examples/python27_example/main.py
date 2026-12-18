# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

from __future__ import absolute_import, print_function

import time
from datetime import datetime
import scorbit

# Set score features - optional, but if you have features that help identify what
# triggered a score increase in GameState.set_score().
# WARNING: in the future releases we can ONLY add new features, but not remove
# existing ones, otherwise indices of score features of old game sessions will be
# broken. Also we should increment G_SCORE_FEATURES_VERSION when new feature(s) added.
G_SCORE_FEATURES = ["ramp", "left spinner", "right spinner", "left slingshot", "right slingshot"]
G_SCORE_FEATURES_VERSION = 1

G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM = 0

# Mutable holder so the event callback can reference the game state even though
# the callback is registered on Config before create_game_state() is called.
gs_holder = [None]

# -------- Dummy functions to simulate game state --------
def is_game_finished(i):
    return i == 99

def is_game_just_started(i):
    return i == 5

def is_game_active(i):
    return 5 <= i < 99

def player1_score(i):
    return 0 if i == 5 else 1000 + i * 500

def has_player2():
    return False

def player2_score():
    return 2000

def has_player3():
    return False

def player3_score():
    return 3000

def has_player4():
    return False

def player4_score():
    return 4000

def current_player():
    return 1

def current_ball(i):
    return i // 33 + 1

def time_to_clear_modes():
    return False

def is_unpair_triggered_by_user():
    return False

# -------- Logger callback --------
def logger_callback(message, level, file, line, timestamp):
    if level == scorbit.LogLevel.Debug:
        return
    level_str = {scorbit.LogLevel.Debug: "DBG", scorbit.LogLevel.Info: "INF",
                 scorbit.LogLevel.Warn: "WRN", scorbit.LogLevel.Error: "ERR"}.get(level, "UNK")
    dt = datetime.fromtimestamp(timestamp / 1000)
    print("[%s] [%s] %s" % (dt.strftime('%Y-%m-%d %H:%M:%S'), level_str, message))

# -------- Key persistence callbacks --------
# These callbacks are used to save and load a key to/from persistent storage.
# The SDK will call these when it needs to persist or retrieve the key.

KEY_FILE_PATH = "scorbit_key.txt"

def save_key_callback(key):
    print("Saving key to file: %s" % KEY_FILE_PATH)
    try:
        with open(KEY_FILE_PATH, 'w') as f:
            f.write(key)
    except Exception as e:
        print("Failed to save key: %s" % e)

def load_key_callback():
    print("Loading key from file: %s" % KEY_FILE_PATH)
    try:
        with open(KEY_FILE_PATH, 'r') as f:
            return f.read()
    except IOError:
        return ""
    except Exception as e:
        print("Failed to load key: %s" % e)
        return ""

# -------- Event callback --------
def events_callback(event):
    global G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM

    gs = gs_holder[0]
    print("Event received: %s" % event.type)

    if event.type == scorbit.EventType.GameStartRequested:
        players_count = event.get_game_start_requested()
        if players_count is not None:
            print("Game start requested with %d player(s)" % players_count)
            G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM = players_count

    elif event.type == scorbit.EventType.CreditsAddRequested:
        result = event.get_credits_add_requested()
        if result is not None:
            credits_to_add, transaction = result
            print("Credits add requested: %d credit(s)" % credits_to_add)
            if gs:
                gs.set_credits_dropped(credits_to_add, transaction, True)

    elif event.type == scorbit.EventType.CreditsStatusRequested:
        print("Credits status requested")
        if gs:
            gs.set_credits_status(False, 10, 20, "")

    elif event.type == scorbit.EventType.PlayersUpdated:
        players_dict = event.get_players_updated()
        if players_dict is not None:
            print("Players updated, count: %d" % len(players_dict))
            for num, info in players_dict.items():
                if info.has_info():
                    print("  Player %d: %s (id: %s)" % (num, info.preferred_name, info.id))
                else:
                    print("  Player %d: unclaimed, claim at %s" % (num, info.claim_deeplink))

    elif event.type == scorbit.EventType.PlayerPictureReady:
        result = event.get_player_picture_ready()
        if result is not None:
            player_num, picture = result
            print("Player %d picture ready: %d bytes" % (player_num, len(picture)))

    elif event.type == scorbit.EventType.DiagnosticsUploadRequested:
        include_recordings = event.get_diagnostics_upload_requested()
        if include_recordings is not None:
            print("Diagnostics upload requested, include_recordings: %s" % include_recordings)
            if gs:
                gs.upload_diagnostics(log_string="example diagnostics log")
                # In a real implementation, you may send log files:
                # gs.upload_diagnostics(log_paths=["path/to/log1.txt", "path/to/log2.txt"], log_string="extra string log message")

    elif event.type == scorbit.EventType.DiagnosticsUploaded:
        success = event.get_diagnostics_uploaded()
        if success is not None:
            print("Diagnostics upload %s" % ("succeeded" if success else "failed"))

    elif event.type == scorbit.EventType.PricingReceived:
        pricing = event.get_pricing_received()
        if pricing is not None:
            print("Pricing received: free_play=%s" % pricing.free_play)
            if pricing.credit_price:
                print("  Credit price: %s (regular: %s)" % (pricing.credit_price, pricing.credit_regular_price))
                if pricing.credit_sale_price:
                    print("  Credit sale price: %s" % pricing.credit_sale_price)
            for bundle in pricing.bundles:
                print("  Bundle: %d credits for %s" % (bundle.credits, bundle.price))

    elif event.type == scorbit.EventType.AchievementUnlocked:
        # Achievements are evaluated by the SDK on every commit; this is one Scorbit granted.
        unlock = event.get_achievement_unlocked()
        if unlock is not None:
            print("Player %d unlocked achievement %s (%s), frame of %d bytes"
                  % (unlock.player, unlock.name, unlock.key, len(unlock.artwork)))

    elif event.type == scorbit.EventType.CompetitionGoalReceived:
        # The SDK installed a player's competition goal and Scorbit confirmed it; the SDK starts
        # and reports the attempt itself, the game only shows it.
        goal = event.get_competition_goal()
        if goal is not None:
            position = goal.position if goal.position > 0 else "any"
            print("Competition goal confirmed: %s for player %s, attempt %s, position %s"
                  % (goal.name, goal.player, goal.attempt, position))

    elif event.type == scorbit.EventType.ChallengeRevealReceived:
        # Optional: a game with its own display may show the challenge after game over; see
        # sb_event_challenge_reveal for the payload and when to show and take it down.
        reveal = event.get_challenge_reveal()
        if reveal is not None:
            venue_machine, doc = reveal
            print("Challenge reveal for %s: %s" % (venue_machine, doc))

    elif event.type == scorbit.EventType.PairingStatusChanged:
        is_paired = event.get_pairing_status_changed()
        if is_paired is not None:
            print("Pairing status changed: %s" % ("paired" if is_paired else "unpaired"))

    # VPIN hosts only: these follow set_vpin_table_mappings() and switch_machine().
    elif event.type == scorbit.EventType.TableMappingsUpdated:
        print("Table mappings updated, read them with table_mappings()")

    elif event.type == scorbit.EventType.MachineChanged:
        venue_machine = event.get_machine_changed()
        if venue_machine is not None:
            print("Machine changed: %s" % venue_machine)

    elif event.type == scorbit.EventType.LiveDmdRequested:
        # Scorbitron daemon only: publish the display with game_state.publish() until the deadline.
        live = event.get_live_dmd_requested()
        if live is not None:
            channel, until = live
            print("Live DMD requested: %s until %d" % (channel, until))

    elif event.type == scorbit.EventType.ConfigReceived:
        config_json = event.get_config_received()
        if config_json is not None:
            print("Config received: %s" % config_json)

def _pair_code_cb(error, short_code):
    if error == scorbit.Error.Success:
        print("Pairing short code: %s" % short_code)
    elif error == scorbit.Error.ApiError:
        print("API error: %s" % short_code)
    else:
        print("Error: %s" % error)

def _top_scores_cb(error, leaderboard):
    if error == scorbit.Error.Success:
        print("Top scores count: %s" % len(leaderboard.entries))
        for entry in leaderboard.entries:
            print(
                "#%s %s %s %s"
                % (entry.rank, entry.player.initials, entry.player.display_name, entry.high_score)
            )
    elif error == scorbit.Error.NotPaired:
        print("Device is not paired")
    elif error == scorbit.Error.ApiError:
        print("API error")
    else:
        print("Error: %s" % error)

def _unpair_cb(error, reply):
    if error == scorbit.Error.Success:
        print("Unpairing successful")
    elif error == scorbit.Error.NotPaired:
        print("Device is not paired")
    elif error == scorbit.Error.ApiError:
        print("API error: %s" % reply)
    else:
        print("Error: %s" % error)

def setup_game_state():
    config = scorbit.Config()
    config.set_provider("dilshodpinball")
    config.set_machine_id(4379)
    config.set_hostname("staging")
    config.set_game_code_version("0.1.0")
    config.set_auto_download_player_pics(True)
    # Hand the DMD frame over with every achievement unlock
    config.set_achievement_artwork(scorbit.AchievementArtwork.Frame)
    config.set_score_features(G_SCORE_FEATURES, G_SCORE_FEATURES_VERSION)

    # Optional: point the UDP heartbeat at a staging or local server.
    # Omit both to use heartbeat.scorbit.io:8443
    # config.set_heartbeat_host("localhost")
    # config.set_heartbeat_port(9443)

    # Optional: set_threads_priority(). If omitted or set to 0, the SDK does not change scheduling
    # for its background threads. Use a positive value (e.g. 10) on Linux to renice those threads.
    # config.set_threads_priority(10)

    # Optional: set_worker_thread_count(). Threads for blocking work (HTTP, crypto, downloads);
    # defaults to 4, clamped to 1-8. Use 2 on single-core hardware.
    # config.set_worker_thread_count(2)

    config.set_encrypted_key('8qWNpMPeO1AbgcoPSsdeUORGmO/hyB70oyrpFyRlYWbaVx4Kuan0CAGaXZWS3JWdgmPL7p9k3UFTwAp5y16L8O1tYaHLGkW4p/yWmA==')

    config.set_save_key_callback(save_key_callback)
    config.set_load_key_callback(load_key_callback)

    # Event callback must be set on Config before create_game_state().
    # We use gs_holder so the callback can reference the game state once it exists.
    config.set_event_callback(events_callback)

    gs = scorbit.create_game_state(config)
    gs_holder[0] = gs
    return gs

def main():
    global G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM

    print("Simple example of Scorbit SDK %s usage" % scorbit.__version__)

    # Setup logger
    scorbit.add_logger_callback(logger_callback, 512)

    gs = setup_game_state()

    # Set capabilities
    gs.set_capabilities(scorbit.Capability.StartGame | scorbit.Capability.CreditDrop)

    gs.request_pair_code(_pair_code_cb)
    gs.request_top_scores(scorbit.LeaderboardScope.Machine,
                          scorbit.LeaderboardPeriod.AllTime,
                          None,
                          scorbit.LeaderboardVpinFilter.RealOnly,
                          _top_scores_cb)

    print("Deeplink for pairing: %s" % gs.pair_deeplink)

    # UUID / serial often fill in after networking; poll after each commit, log once when set.
    is_logged_machine_serial = False

    for i in range(100):
        if i % 10 == 0:
            print("Networking status: %s" % gs.status)

        if is_game_finished(i):
            gs.set_game_finished()

        if is_unpair_triggered_by_user():
            gs.request_unpair(_unpair_cb)

        if is_game_just_started(i):
            gs.set_game_started(scorbit.GameStartOrigin.StartButton)
        else:
            if G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM > 0:
                players_count = G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM
                G_GAME_START_REQUESTED_FROM_LOBBY_PLAYERS_NUM = 0
                for j in range(players_count):
                    gs.set_score(j + 1, 0)
                gs.set_game_started(scorbit.GameStartOrigin.FromLobby)
                print("Game start requested with %d players!" % players_count)

        if is_game_active(i):
            gs.set_score(1, player1_score(i), 2)
            if has_player2(): gs.set_score(2, player2_score(), 1)
            if has_player3(): gs.set_score(3, player3_score(), 1)
            if has_player4(): gs.set_score(4, player4_score(), 1)

            gs.set_active_player(current_player())
            gs.set_current_ball(current_ball(i))

            if i % 10 == 0:
                gs.add_mode("MB:Multiball")
            else:
                gs.remove_mode("MB:Multiball")

            gs.add_mode_expiring("MB:Multiball", 3)
            gs.add_mode("NA:SomeMode")
            gs.remove_mode("NA:AnotherMode")

            # Mark a mode as completed when the player has beaten it. Unlike the modes above,
            # this is not a state but a one-shot event: it doesn't become an active mode, it's
            # reported once in the game session history (completed_modes column) and is used by
            # achievements.
            if i % 10 == 3:
                gs.set_mode_completed("NA:The Tale of the Forty Thieves")

            # Game events are named counters the game adds to, e.g. spinner spins. Like completed
            # modes they are one-shot and are used by achievements ("10,000 spins, for life").
            gs.add_game_event("spins", 3)

            if time_to_clear_modes():
                gs.clear_modes()

        print("Commit cycle %d" % i)
        gs.commit()

        # Log machine serial and UUID at most once, when they become available (non 0 serial)
        if not is_logged_machine_serial:
            sn = gs.machine_serial
            if sn:
                print("Machine serial: %d" % sn)
                u = gs.machine_uuid
                if u:
                    print("Machine UUID: %s" % u)
                is_logged_machine_serial = True

        time.sleep(0.5)

    if hasattr(scorbit, "reset_logger"):
        scorbit.reset_logger()
    gs.destroy()
    print("Example finished")

if __name__ == "__main__":
    main()
