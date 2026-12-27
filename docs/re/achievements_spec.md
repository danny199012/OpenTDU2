# The achievements (the Steam release's list, the Bully toast)

Tags as in CLAUDE.md. Code: `source/game/achievements.{h,cpp}` (the service,
the table, the toast), `player_profile.{h,cpp}` (`AchievementStats`,
`AchievementsDone`), `tools/achievements_fetch.py` (the icons). Built 2026-12-27
(`main`, build 514+).

## What was asked

The owner: *"start adding achievements to the game based off steam release and
there icons … I have open bully which recently got achievements added I want to
try keep to that similar styling for toast pop ups I added a reference … don't
need the gamerscore added to it just the achievement, name, description and
icon."* The reference image is Bully: Anniversary Edition's toast ("ACHIEVEMENT
UNLOCKED / Pole Position / Complete all Go-Kart races · 20G") — the port's
toast copies the look, without the gamerscore line.

## The list [DATA]

The Steam release's 57 achievements, read 2026-11-27 from
`steamcommunity.com/stats/9930/achievements`. The modern page embeds its render
schema as JSON (api_name, name, description, icon_achieved per row) — that JSON
is the source used here, verbatim (typos included: "IA controlled cars",
"objets"). The `id` of every achievement is the Steam **api_name**
(`ACHV_*`), so a future Steamworks bridge maps 1:1; the save lists them as
`achievements = ACHV_COLL_CARAVAN,...` in `profile.sav`.

Caution when re-reading the page: its HTML orders rows by global unlock
percent and the icon-to-name pairing is easy to misread from the rendered
markup (it mis-paired for us). Parse the embedded JSON, not the markup —
`tools/achievements_fetch.py --list` prints the table this doc and the game use.

## The toast (the Bully look)

Open Bully (`E:\Open Bully`, `GameMenu::drawToast`, ImGui foreground draw list)
drew the same reference; its constants are the port's numbers, halved from the
1440p design space into `Renderer2D`'s 1280x720 canvas:

| Part | Value |
|---|---|
| Panel fill | `MakeRGBA(6, 20, 52, 240)` — navy `#061434` |
| Border | `MakeRGBA(240, 172, 28)` — gold `#F0AC1C`, 2 px (4 @1440p), corner radius 9 (18 @1440p) |
| Kicker | "ACHIEVEMENT UNLOCKED", gold, 16 px bold, at panel +90,+11 |
| Name | white, 24 px bold, at +90,+31 |
| Description | `MakeRGBA(190, 200, 225)` — pale blue `#BEC8E1`, 16 px regular, at +90,+61 |
| Panel | height 85, width `max(320, name width + 105, desc width + 105)`, bottom-centre, top rests at y 560 |
| Icon | 71x71 at (+7,+7); gold disc fallback when the file is missing |
| Animation | slide-up 0.3 s from 160 below, hold, slide-down 0.3 s, life 4.0 s, FIFO queue (one at a time, never overlapping) |

The panel and border draw through `Renderer2D::drawTriangles` (a fan from the
centre for the fill, thick line quads for the border — the gauge arc idiom of
`freeride_hud.cpp`), the icon through `drawQuad`, the text through
`drawText` with the game's own Flash fonts (`gpFlash->getTitleFont()` =
Berlin Sans FB bold, `getTextFont()` regular — no TTF loading exists). The
mode draw calls sit at the end of `GMFreeRide::draw` (topmost, and never
inside a photo: the shutter frame is captured in `photoCamera.drawUi` above
it), plus `GMShop::draw` and `GMCasino::draw`. The toast is its own
`begin(1280,720)`/`end()` block, so any canvas state a panel left is fine.

## How unlocks work

`Achievements` is a `GameSystem` service (registered last in
`tdu_instance.cpp`, so its reverse-order `terminate` frees the icon textures
while the device is alive). It ticks every frame before the mode:

- **Migration** — a `profile.sav` without the `achievements` key is older than
  the system: on the first tick everything already true unlocks **silently**
  (no toast flood on the first load) and one `achievements added` save
  records it. A save that has the key behaves normally.
- **Evaluate** — every achievement not yet unlocked checks its trigger;
  new ones unlock idempotently (re-checks never re-fire), save
  (`achievement unlocked`) and queue a toast.
- **The wallet diff** — `Money + PendingMoney` against the last tick:
  a decrease is spending (`Ach.MoneySpent`), which catches every payer (shops,
  casino, quests) without touching their sites.
- **The feed** — `GMFreeRide::tick` hands the frame's speed, odometer, cockpit
  camera, island, FRIM level and car Y over (`AchievementsFeed`); the km /
  cockpit-km / impacts-adjacent counters and the jump, 400-km/h and Hawaii
  trackers accrue there. Contact impacts (`Reckless Driver`) count at the
  traffic `resolveCollision` event site itself (the block's scope closes
  before the HUD-state feed site — do not move it into the feed).

Trigger kinds: `Stat` (a lifetime counter of `PlayerProfile::Ach` reached a
threshold), `Event` (a `DBRewardXP` event exists in `EventsDone`), `Predicate`
(a named rule over the profile + the database), `Locked` (defined, shown,
never unlocks until its mode exists). 35 of the 57 can unlock today, 22 are
locked (multiplayer / clubs / co-op / the poker-table socials / speedtrap /
instant challenges / casino clothes shop).

## The rules, one line each [DATA / INF]

- `houses_own1` — `OwnedHouses` non-empty; the caravan counts (the Steam text
  says "(caravan)") [DATA].
- `any_champ_win` — any `RACING_CHAMP_*` / `RACING_CUP_*` event earned [DATA].
- `cars_3` — `NbCars >= 3` (the card's count, starter included).
- `money_1m` / `big_spender` — wallet / lifetime spending [INF: the port keeps
  its own spending stat; the retail one is in the save's StatisticsData].
- `jump_100` — the same airborne tracker the FRIM's SAUT scoring uses, peak
  over take-off >= 100 m (risk_driving.cpp) [INF].
- `speed400_5s` — 400 km/h held 5 s [INF].
- `wrecks_1` / `wrecks_6` — Jude's bonus-car calls: `PhoneState["WRECKS_*"]`
  flags [DATA: loc 4875].
- `frim_10` — the FRIM gauge at level 10 [DATA].
- `car_classes_all` — owned cars' `DBCarPhysicsData._vehiclecategory` covers
  A7..A1 = 7..1, C4 C3 = 17 16, B4 B3 = 12 11 (licenses.cpp kNames) [DATA].
- `tuning_max` — one car with every `OwnedCarTuning` option at 3 [DATA].
- `licences_all` — every non-championship licence obtained [DATA].
- `photos_ibiza_5` / `photos_all` — the `CRUISING_PHOTOS_<ISLAND>` event count
  (paid once per viewpoint by `judgePhoto`) [INF: `_nbtimesallowed` = the
  island's 20 viewpoints].
- `house_levels_all` — one house per level, from the spot bank's `EPH_L<n>`
  [INF: the bank names encode the level].
- `cars_decorated_5` — 5 distinct cars with stickers or a custom paint [INF].
- `champs_all` — every championship and cup of both islands complete [DATA].
- `cars_all_buyable` — every `DBCarShop` `_id_car` owned (the table
  `Cheats::unlockAllCars` reads) [DATA].
- `casino_car` — `CasinoCarWon` (the slot machine's CASINO_CAR_1) [DATA].
- `roulette_straight` — a winning bet of type Straight
  (`CasinoRoulette::getWinningBets`, counted in `reportRouletteRound`) [DATA].
- `level_60` — the **Global level is the sum of the four skill levels**
  (pause_menu.cpp `pushProgressData`; each 0..15, so 60 is everything maxed)
  [DATA]. `DBPlayerLevel` is title-only — a first implementation thresholded
  it and wrongly unlocked at 0 points; do not go back to it.
- `casino_vip` — `GetCasinoLevel(0) >= 5` (the main progression axis) [DATA:
  the lounge's own message; INF: the axis index].
- `chase_arrests_30` / `chase_escapes_30` — the profile's chase counters
  (`NbChaseArrests` / `NbChaseEscapes`); Steam says "Online", the port counts
  the local chase [INF].
- Missions (`Helping hand`) — `Ach.MissionsDone` counts Jane, Tess and duel
  wins [INF: the retail mission list is the story's, not decoded].

## Icons

The Steam community's own `icon_achieved` art (64x64 JPG). `NOTICE` section 6
forbids game art in the repository, so the icons are **not committed**:
`tools/achievements_fetch.py` downloads them (the script is the provenance
record — every row names its CDN hash) into `<userdata>/achievements/` as
`<ACHV_...>.jpg`. The game resolves the folder: `-achievementsicons <dir>`
first, else `<userdata>/achievements/` (the launcher could sync the folder
later, the way it does the tuner-garage mod's art). A missing icon draws the
gold disc; the load is tried once per session per achievement.

## Tests

- `-achunlock <id|all>` — force an unlock + toast (the `-tattooshop` pattern).
- `-achievementsicons <dir>` — the icon folder.
- The F4 cheats panel has **Steam achievements** (unlock all, toasts queue)
  and **Reset achievements** rows.
- Headless (the verified ones):
  - `opentdu2-main.exe -game C:\TDU2-Gamedata\TestDrive2 -userdata
    C:\temp\otdu2-ach-userdata -gm FREERIDE -skipcine -no3d -nopad -fixedtimestep
    -playername Test -achunlock ACHV_COLL_MILLIONAIRE -autoplay
    "40:shot=C:/OpenTDU2/_ach1.ppm" -exitframe 90`
    -> `Achievements: unlocked 'Get rich or try driving' - ACHV_COLL_MILLIONAIRE
    (1 of 57)`, toast on screen (`docs/images/achievement_toast_millionaire.webp`).
  - Same command again -> no unlock line, toast region empty (idempotent).
  - Money crossing $1M during play (a `profile.sav` with the achievements key
    and `-money 1000001`) -> the same toast from the natural evaluate path.
  - Icons folder absent -> gold disc
    (`docs/images/achievement_toast_fallback.webp`).
- A fresh `profile.sav` gets `achievements =`, the `Ach.*` stat keys, and
  re-loads without re-toasting.

## Not done / next

- An achievements list screen (the pause menu carries the `achievement` icon
  frame already — `pause_menu.cpp:101`).
- Toast chime: the reference plays a bell; the port's audio banks were not
  mined for a UI cue yet.
- The locked 22 unlock as their modes land (multiplayer, clubs, speedtrap,
  instant challenges, the casino's clothes shop and poker socials).
- `Events Accomplished` (all missions) stays locked until the mission list is
  decoded; `Helping hand` uses the port's own mission counter meanwhile.
