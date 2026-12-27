#!/usr/bin/env python3
"""Fetch the Steam release's achievement icons for OpenTDU2 (achievements.h).

Downloads the 57 icons of Test Drive Unlimited 2's Steam achievements from the
Steam community CDN into the game's icon folder, one JPG per achievement id:

    python tools/achievements_fetch.py <target-folder>
    python tools/achievements_fetch.py %USERDATA%/achievements   # the game reads
    python tools/achievements_fetch.py --list                    # the table only

The game loads <dir>/<ACHV_...>.jpg (or -achievementsicons <dir>); a missing
icon draws a gold circle instead. The icons are the Steam community's own
`icon_achieved` art of app 9930 — game art, so they are NOT committed to the
repository (NOTICE section 6: no game art in the repo). This script is the
provenance record: each row names the exact CDN file it downloads.

Schema read 2026-11-27 from https://steamcommunity.com/stats/9930/achievements
(the page's own embedded JSON: api_name, name, description, icon_achieved).
"""

import argparse
import os
import re
import sys
import urllib.request

APP_ID = 9930
CDN = f"https://cdn.fastly.steamstatic.com/steamcommunity/public/images/apps/{APP_ID}"

# api_name -> (icon_achieved hash, display name). The name is informational
# here; the game's own table (source/game/achievements.cpp) is the authority.
ICONS = {
    "ACHV_PROGRESS_LVL_60":              ("f17457b58dc088c68966b0c1bc9c15e44e453c58", "Level 60"),
    "ACHV_PROGRESS_HAWAI":               ("bfc23a1cb2c9adcb027170fefaa63f07a9025445", "Aloha!"),
    "ACHV_RACE_C4_LICENSE":              ("e4e7e99de4647d1a0adc01ed2feb94238e052ab9", "Learning"),
    "ACHV_RACE_ALL_LICENSES":            ("bad2e0bf6a6fd903ba57756c6dfaa04220eb2f76", "Racing School Master"),
    "ACHV_RACE_FIRST_CHAMPIONSHIP_WON":  ("23a063718fb25bee7a512ed00831c67208fc8e5a", "The Beginner"),
    "ACHV_RACE_IBIZA_CUP_I_WON":         ("ad0485a0b61e204569a6230b2c1d4c4677edd622", "King of Ibiza"),
    "ACHV_RACE_ALL_CHAMPS_AND_CUPS":     ("e187b6aec449b2dcdea5fdcfa71344d8e4c1b3b4", "Coronation"),
    "ACHV_RACE_MULTI_WIN_ALL_MODES":     ("26f8a7a133e9de6392f7f8e738dab56b49c7f721", "Multi-Challenger"),
    "ACHV_RACE_INSTANT_CHALLENGE_CASH":  ("09629ac6e4879be3891f6ddb05e6202376d7a31b", "Instant challenge, easy cash!"),
    "ACHV_RACE_COCKPIT_ADDICT":          ("ab4c61a0792bf086b7368ad383353af01487e1e5", "Cockpit Addict"),
    "ACHV_RACE_SUSTAINED_HIGH_SPEED":    ("b842b05029dcff2a3f07b182631c59e9a69f1c6b", "Fast and Luxurious"),
    "ACHV_RACE_CAR_MAX_UPG":             ("dc766c4ab28010919c9599f5ec3fd4ea3c7b39a1", "Tuning Addict"),
    "ACHV_COLL_CARAVAN":                 ("4ad6a68e8ec1d41bcff81eacb7233da60c219175", "My Beautiful Caravan..."),
    "ACHV_COLL_ALL_HOUSES":              ("99c1865985389aa7506925a12d7e428febc14c67", "Subprime crisis?"),
    "ACHV_COLL_FASHION_VICTIM":          ("c5e78741dbc239e7c28712ad64aafea7a56cd52e", "Fashion Victim"),
    "ACHV_COLL_MUMMY":                   ("ebfc02d06786c95cdf2c7adc0b8d3254112fa649", "Mummy"),
    "ACHV_COLL_SMALL_CAR_COLLECTION":    ("956b99e267dcfe8f26ebd0db377273134eb2c59b", "Small Collection"),
    "ACHV_COLL_OWN_ALL_CATEGORIES":      ("0f8291ad865bd0219006eea502da30e2fa99f044", "One of each"),
    "ACHV_COLL_ALL_CARS":                ("afd71fab88480a9c370fda8afb2699d453306c57", "God of Cars"),
    "ACHV_COLL_CAR_DECORATOR":           ("a8981d25de5eeb383f061e004b47a101ed71ab71", "Car-tist"),
    "ACHV_COLL_CASH_DISPENSER":          ("bdebcfa133a27c6c728e596b3e2c6a94db82a511", "Big Spender"),
    "ACHV_COLL_MILLIONAIRE":             ("3b733829c28d3e81461f0c7f6c9eda3bac20e4b1", "Get rich or try driving"),
    "ACHV_CRUIS_RECKLESS":               ("9493b775f6905d62ee6e7349a4e5ed47bd5e1ca5", "Reckless Driver"),
    "ACHV_CRUIS_FROG_CASH":              ("4823a2c720900de387bfd230d5ade1defd9e27fb", "Easy Money"),
    "ACHV_CRUIS_FROG_MAX_BANK":          ("236bcfadb0483952ef3094a6e95f93d3af0ef3fd", "Hard earned money"),
    "ACHV_CRUIS_LONG_JUMP":              ("1577fea3fb8be89131635107b37d0e54a5d82af8", "Kangaroo"),
    "ACHV_CRUIS_200_KM":                 ("71360be94b267159a74fcbeb438bfdec86f89276", "Cruising"),
    "ACHV_CRUIS_1000_KM":                ("c6bbcb6832c694cbae0712b7bb02a8b3d5eb09bc", "Road Eater"),
    "ACHV_CRUIS_5000_KM":                ("1079e36f410fd74b30291ba7cb34a976a703c2c2", "The Explorer"),
    "ACHV_CRUIS_WIN_10_EVENTS":          ("faa72431b62d93caf37d56d12cc6bac094c167fb", "Helping hand"),
    "ACHV_CRUIS_WIN_ALL_EVENTS":         ("6d120d1a90a460c0b7caa27a9b5914aa8a70cd9c", "Events Accomplished"),
    "ACHV_CRUIS_5_VIEWPOINTS":           ("0908e9615a4c1135ddea2c2f728b6e797588386a", "Ibiza Photographer"),
    "ACHV_CRUIS_ALL_VIEWPOINTS":         ("74d2413031a94d79c6be9001891430f27d0ae38f", "Reporter"),
    "ACHV_CRUIS_1_TREASURE_HUNT_CAR":    ("a3aa2794d687641c31e0332e5f52ca06bf578bcd", "Hey! What's this car?!"),
    "ACHV_CRUIS_ALL_TREASURE_HUNT_CARS": ("51cefdc7c46b80921c6c7fba0d9ceccee5ad9c76", "Tyrannosaurus wrecks"),
    "ACHV_SOC_CRC_ADDICT":               ("bf2eb68bff323b4f735e8f2daefc7f5d878569b6", "Me against all of you"),
    "ACHV_SOC_JOIN_AND_INVITE_100_FRIENDS": ("24008d73b62e26448fffe1ea3d055058f8029be0", "Social Butterfly"),
    "ACHV_SOC_CODRIVER":                 ("c8144fccc8c22e9977285d104c1b88d700c6eea6", "Better than a GPS"),
    "ACHV_SOC_CLUB_CAR_DRIVEN":          ("fb5a636de247c74eb469d7d135c46808ed08f6ce", "Exclusive Car"),
    "ACHV_SOC_ALL_CLUB_CARS_DRIVEN":     ("1d04aeda6f4bfe2dbb567a79c8e8b73bafdaa47f", "Exclusive CarS"),
    "ACHV_SOC_CLUB_INNER_150_KM":        ("255f2f6398ea34508888fa08980d3482f73f57b5", "My Club and Me"),
    "ACHV_SOC_CLUB_VS_30_WON":           ("afeec820dbe927691c71249152e959caf45bc6ee", "Club Basher"),
    "ACHV_SOC_SHERIFF":                  ("535e7a62a04749e14d39375054890c81058bc55b", "Marshall"),
    "ACHV_SOC_FUGITIVE":                 ("596b7ca1b6df4cb50c4fe96dd8995dca973b4ddb", "Fugitive Wanted"),
    "ACHV_CASINO_DLC_RISKS":             ("3508d46f332cbfde6bd1cf48dcfbe0ba92e0c85e", "Risk Taker"),
    "ACHV_CASINO_DLC_ISLAND_KEEPER":     ("b0bf0af90654636ae066b4c9fc0ad1a54b81aa43", "Island Caretaker"),
    "ACHV_CASINO_DLC_APERO":             ("a8008ec0962ca7c9f80ccc79fa967d382070c0eb", "Drinks"),
    "ACHV_CASINO_DLC_BOUNTY_HUNTER":     ("fd3ffe0d8952021264ad18c0789ea3fd427375f1", "Wanted"),
    "ACHV_CASINO_DLC_ONE_OUT_OF_38":     ("182d7c5458373b50956d58ebae77cd6787fe2231", "1-in-38 Chance"),
    "ACHV_CASINO_DLC_TEST_DRIVE_READY":  ("3b6139d1b3c896515f41c4467e761db31d0e30b7", "Ready to play TDU2?"),
    "ACHV_CASINO_DLC_FASHION_VICTIM":    ("0ca12c9a2ff3aa5d09ce2cdf9f2fa313be6dd21b", "Casino Fashion Victim"),
    "ACHV_CASINO_DLC_SOCIAL":            ("eb6fb7c01437e4da09acbdf71d8a59404d69a65a", "Socializing"),
    "ACHV_CASINO_DLC_VIP":               ("90441784369f5a590fda184f3f268c29b1650e5a", "V.I.P."),
    "ACHV_RACE_RADARS":                  ("ac7f840181b10db4d2a73c09b65692b0ab1c1609", "Say \"Cheese\"!"),
    "ACHV_SOC_MULTI_COOP_150_KM":        ("d7716a9362a5493a0fca77d97367ac38134aa967", "Co-op Challenger"),
    "ACHV_SOC_KYD_IMPOSSIBLE":           ("b8237c7448895915ab083db9843c54a5527bf061", "Keep your distance"),
    "ACHV_CASINO_DLC_WESTERN":           ("bf930cbdb2c32e534c1f2e1858a57d335b0697a0", "Western"),
}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("target", nargs="?", help="the icon folder the game reads (<userdata>/achievements)")
    parser.add_argument("--list", action="store_true", help="print the table and exit")
    args = parser.parse_args()

    if args.list:
        for api, (icon, name) in sorted(ICONS.items()):
            print(f"{api}\t{name}\t{CDN}/{icon}.jpg")
        print(f"-- {len(ICONS)} of the {57} Steam achievements", file=sys.stderr)
        return 0

    if not args.target:
        parser.error("a target folder is required (or --list)")
    if len(ICONS) != 57:
        print(f"the table has {len(ICONS)} rows, expected 57", file=sys.stderr)
        return 1

    target = args.target
    os.makedirs(target, exist_ok=True)
    done = skipped = failed = 0
    for api, (icon, _name) in sorted(ICONS.items()):
        path = os.path.join(target, api + ".jpg")
        if os.path.isfile(path) and os.path.getsize(path) > 0:
            skipped += 1
            continue
        url = f"{CDN}/{icon}.jpg"
        try:
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read()
            if not data.startswith(b"\xff\xd8"):  # JPEG magic
                raise ValueError("not a JPEG")
            with open(path, "wb") as file:
                file.write(data)
            done += 1
        except Exception as exc:  # noqa: BLE001 - report and keep going
            failed += 1
            print(f"FAILED {api}: {exc}", file=sys.stderr)
    print(f"{done} downloaded, {skipped} already there, {failed} failed -> {target}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
