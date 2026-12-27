#include "shared.h"
#include "achievements.h"

#include "core/math.h"
#include "database/gs_database.h"
#include "filesystem/gs_file.h"
#include "flash/gs_flash.h"
#include "game/casino/casino_progression.h"
#include "game/licenses.h"
#include "game/player_profile.h"
#include "game/skill_levels.h"
#include "render/font.h"
#include "render/gs_render.h"
#include "render/image_file.h"
#include "render/texture_cache.h"
#include "render/renderer_2d.h"
#include "system/cmd_line.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

// ---------------------------------------------------------------------------
// The table. Names and descriptions are the Steam release's schema, verbatim
// (the page's own JSON: api_name, name, description, icon_achieved — 57 rows,
// read 2026-11-27; their typos included: "IA controlled cars", "objets"). The
// id is the Steam api_name, so a future Steamworks bridge maps 1:1. No
// gamerscore: the owner asked for the Bully toast without it. Icon =
// <icon dir>/<id>.jpg, the schema's icon_achieved hash (the hash table is in
// tools/achievements_fetch.py, which downloads the icons).
//
// The triggers ride the systems the port already has (notes in
// docs/re/achievements_spec.md): the DBRewardXP events (licences, cups), the
// profile's own counters (chase arrests / escapes, FRIM, the casino) and the
// new PlayerProfile::Ach lifetime stats (km, money spent...). The online-only
// rows (multiplayer, clubs, the poker-table socials) are Locked: defined,
// shown, never unlocked until their mode exists.
// ---------------------------------------------------------------------------
namespace {
    const Achievement kTable[57] = {
        { "ACHV_COLL_CARAVAN", "My Beautiful Caravan...",
         "Own 1 house (caravan)", Achievement::Kind::Predicate, 0, nullptr,
         "houses_own1" },
        { "ACHV_RACE_C4_LICENSE", "Learning", "Obtain The C4 license",
         Achievement::Kind::Event, 0, "RACING_LICENCE_C4" },
        { "ACHV_RACE_FIRST_CHAMPIONSHIP_WON", "The Beginner",
         "Win a championship", Achievement::Kind::Predicate, 0, nullptr,
         "any_champ_win" },
        { "ACHV_CRUIS_200_KM", "Cruising", "Drive 200 km (124 miles)",
         Achievement::Kind::Stat, static_cast<int32_t>( eAchStat::KmDriven ) },
        { "ACHV_CRUIS_RECKLESS", "Reckless Driver",
         "Drive around and hit 100 IA controlled cars and destructible objets", Achievement::Kind::Stat, static_cast<int32_t>( eAchStat::Impacts ) },
        { "ACHV_COLL_SMALL_CAR_COLLECTION", "Small Collection",
         "Own 3 different cars", Achievement::Kind::Predicate, 0, nullptr,
         "cars_3" },
        { "ACHV_CRUIS_1000_KM", "Road Eater", "Drive 1000 km (621 miles)",
         Achievement::Kind::Stat, static_cast<int32_t>( eAchStat::KmDriven ) },
        { "ACHV_PROGRESS_HAWAI", "Aloha!", "Make it to Hawaii",
         Achievement::Kind::Predicate, 0, nullptr, "been_hawaii" },
        { "ACHV_COLL_CASH_DISPENSER", "Big Spender", "Spend 1 million dollars",
         Achievement::Kind::Stat,
         static_cast<int32_t>( eAchStat::MoneySpent ) },
        { "ACHV_COLL_MILLIONAIRE", "Get rich or try driving",
         "Possess 1 million dollars", Achievement::Kind::Predicate, 0, nullptr,
         "money_1m" },
        { "ACHV_CRUIS_LONG_JUMP", "Kangaroo",
         "Make a 100 m (109 yd) jump (any game mode)", Achievement::Kind::Predicate, 0, nullptr, "jump_100" },
        { "ACHV_RACE_SUSTAINED_HIGH_SPEED", "Fast and Luxurious",
         "Drive at 400 km/h (249 mph) during 5 sec. (any game mode)", Achievement::Kind::Predicate, 0, nullptr, "speed400_5s" },
        { "ACHV_RACE_IBIZA_CUP_I_WON", "King of Ibiza", "Win Ibiza Cup, area 1",
         Achievement::Kind::Event, 0, "RACING_CUP_IBIZA1" },
        { "ACHV_CRUIS_WIN_10_EVENTS", "Helping hand", "Succeed in 10 missions",
         Achievement::Kind::Stat,
         static_cast<int32_t>( eAchStat::MissionsDone ) },
        { "ACHV_CRUIS_1_TREASURE_HUNT_CAR", "Hey! What's this car?!",
         "Own 1 bonus car (treasure hunt)", Achievement::Kind::Predicate, 0,
         nullptr, "wrecks_1" },
        { "ACHV_RACE_COCKPIT_ADDICT", "Cockpit Addict",
         "Drive 500 km (311 miles) using the cockpit view (any game mode)", Achievement::Kind::Stat,
         static_cast<int32_t>( eAchStat::CockpitKm ) },
        { "ACHV_CRUIS_FROG_MAX_BANK", "Hard earned money",
         "Bank the maximum level of F.R.I.M. (10)", Achievement::Kind::Predicate, 0, nullptr, "frim_10" },
        { "ACHV_COLL_OWN_ALL_CATEGORIES", "One of each",
         "Own a car from each category (A7-A6-A5-A4-A3-A2-A1, C4-C3, B4-B3)", Achievement::Kind::Predicate, 0, nullptr, "car_classes_all" },
        { "ACHV_RACE_INSTANT_CHALLENGE_CASH", "Instant challenge, easy cash!",
         "Earn $10 000 in instant challenges", Achievement::Kind::Locked },
        { "ACHV_RACE_RADARS", "Say \"Cheese\"!",
         "Get clocked by the radar 100 times (Speedtrap game mode)", Achievement::Kind::Locked },
        { "ACHV_CRUIS_5000_KM", "The Explorer", "Drive 5000 km (3107 miles)",
         Achievement::Kind::Stat, static_cast<int32_t>( eAchStat::KmDriven ) },
        { "ACHV_RACE_CAR_MAX_UPG", "Tuning Addict",
         "Tune a car to the max level", Achievement::Kind::Predicate, 0,
         nullptr, "tuning_max" },
        { "ACHV_RACE_ALL_LICENSES", "Racing School Master",
         "Obtain all licenses", Achievement::Kind::Predicate, 0, nullptr,
         "licences_all" },
        { "ACHV_CRUIS_5_VIEWPOINTS", "Ibiza Photographer",
         "Find 5 viewpoints on Ibiza (photographer)", Achievement::Kind::Predicate, 0, nullptr, "photos_ibiza_5" },
        { "ACHV_COLL_ALL_HOUSES", "Subprime crisis?",
         "Own one house of each level", Achievement::Kind::Predicate, 0,
         nullptr, "house_levels_all" },
        { "ACHV_COLL_CAR_DECORATOR", "Car-tist", "Decorate 5 different cars",
         Achievement::Kind::Predicate, 0, nullptr, "cars_decorated_5" },
        { "ACHV_RACE_ALL_CHAMPS_AND_CUPS", "Coronation",
         "Win all championships & cups", Achievement::Kind::Predicate, 0,
         nullptr, "champs_all" },
        { "ACHV_CRUIS_FROG_CASH", "Easy Money", "Earn $100 000 with F.R.I.M.",
         Achievement::Kind::Stat,
         static_cast<int32_t>( eAchStat::FrimBanked ) },
        { "ACHV_COLL_ALL_CARS", "God of Cars", "Own all purchasable cars",
         Achievement::Kind::Predicate, 0, nullptr, "cars_all_buyable" },
        { "ACHV_CRUIS_ALL_TREASURE_HUNT_CARS", "Tyrannosaurus wrecks",
         "Own all 6 bonus cars (treasure hunt)", Achievement::Kind::Predicate,
         0, nullptr, "wrecks_6" },
        { "ACHV_SOC_CLUB_CAR_DRIVEN", "Exclusive Car", "Drive a Club car",
         Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_TEST_DRIVE_READY", "Ready to play TDU2?",
         "Casino: Get the luxury car displayed in the entrance hall", Achievement::Kind::Predicate, 0, nullptr, "casino_car" },
        { "ACHV_SOC_JOIN_AND_INVITE_100_FRIENDS", "Social Butterfly",
         "Join and invite friends 100 times (any game mode)", Achievement::Kind::Locked },
        { "ACHV_CRUIS_WIN_ALL_EVENTS", "Events Accomplished",
         "Achieve all missions", Achievement::Kind::Locked },
        { "ACHV_COLL_FASHION_VICTIM", "Fashion Victim",
         "Change your clothes or hairstyle 40 times", Achievement::Kind::Stat,
         static_cast<int32_t>( eAchStat::ClothesChanges ) },
        { "ACHV_CASINO_DLC_ONE_OUT_OF_38", "1-in-38 Chance",
         "Casino: Win a straight-up bet at Roulette", Achievement::Kind::Predicate, 0, nullptr, "roulette_straight" },
        { "ACHV_CRUIS_ALL_VIEWPOINTS", "Reporter",
         "Find all viewpoints (photographer)", Achievement::Kind::Predicate, 0,
         nullptr, "photos_all" },
        { "ACHV_CASINO_DLC_FASHION_VICTIM", "Casino Fashion Victim",
         "Casino: Buy all clothes available in the Casino Clothes Shop", Achievement::Kind::Locked },
        { "ACHV_PROGRESS_LVL_60", "Level 60", "Reach level 60",
         Achievement::Kind::Predicate, 0, nullptr, "level_60" },
        { "ACHV_CASINO_DLC_VIP", "V.I.P.",
         "Casino: Become VIP of the Casino by reaching level 5", Achievement::Kind::Predicate, 0, nullptr, "casino_vip" },
        { "ACHV_SOC_MULTI_COOP_150_KM", "Co-op Challenger",
         "Drive 150 km (93 miles) in \"Keep Your Distance\" and \"Follow the "
          "Leader\" modes", Achievement::Kind::Locked },
        { "ACHV_SOC_CODRIVER", "Better than a GPS",
         "Invite 10 players to drive with you in your car", Achievement::Kind::Locked },
        { "ACHV_SOC_ALL_CLUB_CARS_DRIVEN", "Exclusive CarS",
         "Drive all Club cars", Achievement::Kind::Locked },
        { "ACHV_SOC_CLUB_INNER_150_KM", "My Club and Me",
         "Drive 150 km (93 miles) in intra-Club challenges", Achievement::Kind::Locked },
        { "ACHV_SOC_CRC_ADDICT", "Me against all of you",
         "Play 40 challenges in the Community Racing Center", Achievement::Kind::Locked },
        { "ACHV_SOC_CLUB_VS_30_WON", "Club Basher",
         "Win 30 Club vs Club challenges", Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_APERO", "Drinks",
         "Casino: Have 10 cocktails at once at a poker table", Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_ISLAND_KEEPER", "Island Caretaker",
         "Casino: Wake up the Island caretaker", Achievement::Kind::Locked },
        { "ACHV_SOC_SHERIFF", "Marshall",
         "Arrest 30 outlaws in Online Chase Mode", Achievement::Kind::Predicate, 0, nullptr, "chase_arrests_30" },
        { "ACHV_CASINO_DLC_BOUNTY_HUNTER", "Wanted",
         "Casino: Get the right look to get the reward", Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_RISKS", "Risk Taker",
         "Casino: Give up a Three of a Kind while playing Video Poker and win "
          "the next hand", Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_WESTERN", "Western",
         "Casino: Play the \"duel\" emote at the same time as your rival at a "
          "poker table for two", Achievement::Kind::Locked },
        { "ACHV_COLL_MUMMY", "Mummy",
         "Complete 20 multiplayer challenges with bandages", Achievement::Kind::Locked },
        { "ACHV_RACE_MULTI_WIN_ALL_MODES", "Multi-Challenger",
         "Win 5 challenges in each multiplayer mode (Race, Speed, Speedtrap)", Achievement::Kind::Locked },
        { "ACHV_SOC_FUGITIVE", "Fugitive Wanted",
         "Outrun the police 30 times in Online Chase Mode", Achievement::Kind::Predicate, 0, nullptr, "chase_escapes_30" },
        { "ACHV_SOC_KYD_IMPOSSIBLE", "Keep your distance",
         "Drive for 15 sec. above 100 km/h (62 mph) with 8 players  in \"Keep "
          "Your Distance\" mode", Achievement::Kind::Locked },
        { "ACHV_CASINO_DLC_SOCIAL", "Socializing",
         "Casino: Unlock all cocktails and emotes", Achievement::Kind::Locked },
    };

    // The Stat thresholds, in eAchStat order (km for the two km stats, dollars,
    // counts).
    constexpr int32_t kStatThreshold[static_cast<int32_t>( eAchStat::Count )] =
        { 200, 500, 1000000, 40, 10, 100, 100000 };

    // The toast's colours: Open Bully's (the Bully: Anniversary Edition look).
    constexpr uint32_t kToastFill =
        0xf0341406u; // MakeRGBA(6, 20, 52, 240), navy
    constexpr uint32_t kToastGold = 0xff1cacf0u; // MakeRGBA(240, 172, 28), gold
    constexpr uint32_t kToastName = 0xffffffffu; // white
    constexpr uint32_t kToastDesc =
        0xffe1c8beu; // MakeRGBA(190, 200, 225), pale blue

    // The predicate rules, named by the table. Each answers "is it true now"
    // over the profile (and the database where the question is about the game's
    // data).
    bool evaluateRule( const char *pRule ) {
        const PlayerProfile &profile = GetPlayerProfile();
        const AchievementStats &stats = profile.Ach;
        const std::string rule = pRule != nullptr ? pRule : "";
        if ( rule == "houses_own1" ) {
            // The caravan counts: it is the house the story gives, and the
            // Steam description says "(caravan)" [DATA; estate_menu's
            // COLLECTION_HOUSES pays it too].
            return !profile.OwnedHouses.empty();
        }
        if ( rule == "any_champ_win" ) {
            for ( const auto &done : profile.EventsDone ) {
                if ( done.second > 0 &&
                     ( done.first.compare( 0, 13, "RACING_CHAMP_" ) == 0 ||
                       done.first.compare( 0, 11, "RACING_CUP_" ) == 0 ) ) {
                    return true;
                }
            }
            return false;
        }
        if ( rule == "cars_3" ) {
            // The card's count (the starter car included; it starts at 1).
            return profile.NbCars >= 3;
        }
        if ( rule == "been_hawaii" ) {
            return stats.bBeenHawaii;
        }
        if ( rule == "money_1m" ) {
            return profile.Money >= 1000000;
        }
        if ( rule == "jump_100" ) {
            return stats.bJumped100m;
        }
        if ( rule == "speed400_5s" ) {
            return stats.bDrove400kmh5s;
        }
        if ( rule == "wrecks_1" || rule == "wrecks_6" ) {
            // Jude's bonus-car calls: one PhoneState flag per finished wreck
            // area
            // ("WRECKS_<ISLAND>_<n>", the wreck find in gm_freeride.cpp) [DATA:
            // loc 4875].
            int32_t cars = 0;
            for ( const auto &state : profile.PhoneState ) {
                if ( state.second > 0 &&
                     state.first.compare( 0, 7, "WRECKS_" ) == 0 ) {
                    cars++;
                }
            }
            return rule == "wrecks_1" ? cars >= 1 : cars >= 6;
        }
        if ( rule == "frim_10" ) {
            return stats.bFrimMaxLevel;
        }
        if ( rule == "car_classes_all" ) {
            // A7 A6 A5 A4 A3 A2 A1 C4 C3 B4 B3 =
            // DBCarPhysicsData._vehiclecategory 7 6 5 4 3 2 1 17 16 12 11
            // (licenses.cpp kNames) [DATA].
            static constexpr int32_t kWanted[] = { 7, 6,  5,  4,  3, 2,
                                                   1, 17, 16, 12, 11 };
            if ( gpDatabase == nullptr ) {
                return false;
            }
            std::vector<int32_t> ids = profile.OwnedCars;
            for ( const OwnedCar &car : profile.Garage ) {
                ids.push_back( car.IdCar );
            }
            const XmbValue root = gpDatabase->getDocument().getRoot();
            const uint32_t rows = root.getArraySize( "DBCarPhysicsData" );
            int32_t have[18] = {};
            for ( int32_t id : ids ) {
                for ( uint32_t i = 0; i < rows; i++ ) {
                    const XmbValue car =
                        root.getArrayElement( "DBCarPhysicsData", i );
                    if ( static_cast<int32_t>( car["_id_car"].asInt() ) ==
                         id ) {
                        const int32_t category = static_cast<int32_t>(
                            car["_vehiclecategory"].asInt() );
                        if ( category >= 0 && category < 18 ) {
                            have[category] = 1;
                        }
                        break;
                    }
                }
            }
            bool all = true;
            for ( const int32_t wanted : kWanted ) {
                all = all && have[wanted] != 0;
            }
            return all;
        }
        if ( rule == "tuning_max" ) {
            // Every tuning option of one car at its max (0..3 each).
            for ( const auto &tuning : profile.OwnedCarTuning ) {
                if ( tuning.second.Accel >= 3 && tuning.second.Braking >= 3 &&
                     tuning.second.Speed >= 3 ) {
                    return true;
                }
            }
            return false;
        }
        if ( rule == "licences_all" ) {
            // Every driving-school licence, not the championships.
            const std::vector<LicenseInfo> &licenses = GetLicenses();
            int32_t count = 0;
            for ( const LicenseInfo &license : licenses ) {
                if ( license.bChampionship ) {
                    continue;
                }
                if ( !IsLicenseObtained( license ) ) {
                    return false;
                }
                count++;
            }
            return count > 0;
        }
        if ( rule == "photos_ibiza_5" || rule == "photos_all" ) {
            // The photo award pays CRUISING_PHOTOS_<ISLAND> once per viewpoint
            // (gm_freeride.cpp judgePhoto), so the EventsDone count is the
            // photo count [INF: the event's _nbtimesallowed = the island's
            // viewpoints].
            const auto ibiza =
                profile.EventsDone.find( "CRUISING_PHOTOS_IBIZA" );
            const auto hawai =
                profile.EventsDone.find( "CRUISING_PHOTOS_HAWAI" );
            const int32_t ibizaCount =
                ibiza != profile.EventsDone.end() ? ibiza->second : 0;
            const int32_t hawaiCount =
                hawai != profile.EventsDone.end() ? hawai->second : 0;
            return rule == "photos_ibiza_5"
                       ? ibizaCount >= 5
                       : ( ibizaCount + hawaiCount ) >=
                             40; // photospot.xml: 20 per island [DATA]
        }
        if ( rule == "house_levels_all" ) {
            // One house of each level. The level is the spot bank's own
            // (EPH_L0C..L3: the digit after the L) [DATA: the bank names].
            if ( profile.OwnedHouses.empty() ) {
                return false;
            }
            bool have[4] = {};
            for ( const std::string &house : profile.OwnedHouses ) {
                const size_t at = house.find( "_L" );
                if ( at + 2 < house.size() && house[at + 2] >= '0' &&
                     house[at + 2] <= '3' ) {
                    have[house[at + 2] - '0'] = true;
                }
            }
            return have[0] && have[1] && have[2] && have[3];
        }
        if ( rule == "cars_decorated_5" ) {
            // Stickers placed or a custom paint ordered, distinct cars (the
            // sticker shop's two pages).
            std::vector<int32_t> ids;
            ids.reserve( profile.OwnedCarStickers.size() +
                         profile.OwnedCarCustomPaints.size() );
            for ( const auto &stickers : profile.OwnedCarStickers ) {
                if ( !stickers.second.empty() ) {
                    ids.push_back( stickers.first );
                }
            }
            for ( const auto &paint : profile.OwnedCarCustomPaints ) {
                ids.push_back( paint.first );
            }
            std::sort( ids.begin(), ids.end() );
            ids.erase( std::unique( ids.begin(), ids.end() ), ids.end() );
            return static_cast<int32_t>( ids.size() ) >= 5;
        }
        if ( rule == "champs_all" ) {
            // Every championship and cup of both islands complete.
            bool any = false;
            for ( const int32_t island : { 0, 1 } ) {
                for ( const LicenseInfo *pChampionship :
                      GetChampionships( island ) ) {
                    any = true;
                    if ( !IsChampionshipComplete( *pChampionship ) ) {
                        return false;
                    }
                }
            }
            return any;
        }
        if ( rule == "cars_all_buyable" ) {
            // Every DBCarShop car owned (Cheats::unlockAllCars reads the same
            // table; the story cars are not shop rows) [DATA: the shop table].
            if ( gpDatabase == nullptr ) {
                return false;
            }
            const XmbValue root = gpDatabase->getDocument().getRoot();
            const uint32_t rows = root.getArraySize( "DBCarShop" );
            if ( rows == 0 ) {
                return false;
            }
            for ( uint32_t i = 0; i < rows; i++ ) {
                const int32_t id = static_cast<int32_t>(
                    root.getArrayElement( "DBCarShop", i )["_id_car"].asInt() );
                if ( std::find( profile.OwnedCars.begin(),
                                profile.OwnedCars.end(),
                                id ) == profile.OwnedCars.end() ) {
                    return false;
                }
            }
            return true;
        }
        if ( rule == "casino_car" ) {
            return profile
                .CasinoCarWon; // the slot machine's DBRewardCar CASINO_CAR_1
        }
        if ( rule == "roulette_straight" ) {
            return stats.RouletteStraightWins >= 1;
        }
        if ( rule == "level_60" ) {
            // The Global level is the sum of the four skill levels
            // (pause_menu.cpp pushProgressData); each skill is 0..15, so 60 is
            // every one maxed [DATA]. DBPlayerLevel is title-only - no points
            // to threshold here.
            int32_t globalLevel = 0;
            for ( int32_t skill = 0; skill < 4; skill++ ) {
                const int32_t index = FindSkillLevelIndex(
                    GetSkillLevels( skill ), profile.Points[skill] );
                globalLevel +=
                    index >= 0
                        ? GetSkillLevels( skill )[static_cast<size_t>( index )]
                              .Level
                        : 0;
            }
            return globalLevel >= 60;
        }
        if ( rule == "casino_vip" ) {
            // The VIP status is the main progression axis's level 5 (the
            // lounge's own message says "casino level 5") [DATA: the message;
            // INF: axis 0].
            return GetCasinoLevel( 0 ) >= 5;
        }
        if ( rule == "chase_arrests_30" ) {
            // "Online Chase Mode" on Steam; the port counts the local chase's.
            return profile.NbChaseArrests >= 30;
        }
        if ( rule == "chase_escapes_30" ) {
            return profile.NbChaseEscapes >= 30;
        }
        return false;
    }
} // namespace

const std::vector<Achievement> &Achievements::GetTable() {
    static const std::vector<Achievement> table(
        kTable, kTable + sizeof( kTable ) / sizeof( kTable[0] ) );
    return table;
}

const Achievement *FindAchievement( const char *pId ) {
    for ( const Achievement &achievement : Achievements::GetTable() ) {
        if ( StringCmpI( achievement.Id.c_str(), pId ) == 0 ) {
            return &achievement;
        }
    }
    return nullptr;
}

bool Achievements::IsUnlocked( const char *pId ) {
    const std::vector<std::string> &done = GetPlayerProfile().AchievementsDone;
    return std::find_if( done.begin(), done.end(),
                         [pId]( const std::string &id ) {
                             return StringCmpI( id.c_str(), pId ) == 0;
                         } ) != done.end();
}

Achievements &GetAchievements() {
    static Achievements instance;
    return instance;
}

bool Achievements::initialize( TestDriveGameInstance *pInstance ) {
    GameSystem::initialize( pInstance );
    icons.assign( GetTable().size(), Icon() );
    requestUnlockFromCommandLine();
    return true;
}

void Achievements::loadIconsDir() {
    if ( !iconDir.empty() ) {
        return;
    }
    // -achievementsicons <dir> wins (the headless tests point it at the
    // download), else <userdata>/achievements/ (tools/achievements_fetch.py).
    if ( const char *pDir = CmdLine::GetArgValue( "-achievementsicons" ) ) {
        iconDir = pDir;
        return;
    }
    if ( gpFile != nullptr ) {
        const std::filesystem::path path =
            gpFile->getUserDataFolder() / "achievements";
        std::error_code ec;
        if ( std::filesystem::is_directory( path, ec ) ) {
            iconDir = path.u8string();
        }
    }
}

void Achievements::tick( float deltaTime ) {
    // The unlock checks need a profile (the login screens have none yet).
    PlayerProfile &profile = GetPlayerProfile();
    if ( profile.Name.empty() ) {
        return;
    }
    // A queued -achunlock (the profile loads after the services initialize).
    if ( !pendingCommandUnlock.empty() ) {
        const std::string id = pendingCommandUnlock;
        pendingCommandUnlock.clear();
        if ( StringCmpI( id.c_str(), "all" ) == 0 ) {
            unlockAll( true );
        } else if ( const Achievement *pAchievement =
                        FindAchievement( id.c_str() ) ) {
            loadIconsDir();
            unlock( *pAchievement, true );
        } else {
            OTDU_LOG_WARN( "Achievements: -achunlock: no achievement '%s'\n",
                           id.c_str() );
        }
    }

    // The wallet's decreases are the spending (Big Spender). The diff catches
    // every payer (the shops, the casino, the quests) without touching them.
    const int64_t wallet =
        static_cast<int64_t>( profile.Money ) + profile.PendingMoney;
    if ( lastWallet >= 0 && wallet < lastWallet ) {
        profile.Ach.MoneySpent += lastWallet - wallet;
    }
    lastWallet = wallet;

    // A save without the achievements key: the system is newer than the save.
    // Everything already true unlocks silently once (no toast flood on the
    // first load), then the save carries the list like any other.
    if ( !bMigrated ) {
        bMigrated = true;
        if ( profile.AchievementsDone.empty() ) {
            evaluate( false );
            SaveProfile( "achievements added" );
            return;
        }
    }

    evaluate( true );

    // The toast's timing (the draw only renders; the modes call it).
    if ( !toastQueue.empty() ) {
        toastAge += deltaTime;
        if ( toastAge >= kToastLife ) {
            toastAge = 0.0f;
            toastQueue.pop_front();
        }
    }
}

void Achievements::evaluate( bool bToast ) {
    PlayerProfile &profile = GetPlayerProfile();
    for ( const Achievement &achievement : GetTable() ) {
        if ( IsUnlocked( achievement.Id.c_str() ) ) {
            continue;
        }
        bool bDue = false;
        switch ( achievement.Trigger ) {
        case Achievement::Kind::Stat: {
            const AchievementStats &stats = profile.Ach;
            const int32_t threshold = kStatThreshold[achievement.Stat];
            switch ( static_cast<eAchStat>( achievement.Stat ) ) {
            case eAchStat::KmDriven:
                bDue = stats.KmDriven >= static_cast<float>( threshold );
                break;
            case eAchStat::CockpitKm:
                bDue = stats.CockpitKm >= static_cast<float>( threshold );
                break;
            case eAchStat::MoneySpent:
                bDue = stats.MoneySpent >= threshold;
                break;
            case eAchStat::ClothesChanges:
                bDue = stats.ClothesChanges >= threshold;
                break;
            case eAchStat::MissionsDone:
                bDue = stats.MissionsDone >= threshold;
                break;
            case eAchStat::Impacts:
                bDue = stats.Impacts >= threshold;
                break;
            case eAchStat::FrimBanked:
                bDue = stats.FrimBanked >= threshold;
                break;
            default:
                break;
            }
            break;
        }
        case Achievement::Kind::Event: {
            const auto done = profile.EventsDone.find( achievement.pEvent );
            bDue = done != profile.EventsDone.end() && done->second > 0;
            break;
        }
        case Achievement::Kind::Predicate:
            bDue = evaluateRule( achievement.pRule );
            break;
        case Achievement::Kind::Locked:
        default:
            break;
        }
        if ( bDue ) {
            unlock( achievement, bToast );
        }
    }
}

void Achievements::unlock( const Achievement &achievement, bool bToast ) {
    PlayerProfile &profile = GetPlayerProfile();
    if ( IsUnlocked( achievement.Id.c_str() ) ) {
        return;
    }
    profile.AchievementsDone.push_back( achievement.Id );
    OTDU_LOG_INFO( "Achievements: unlocked '%s' - %s (%d of %zu)\n",
                   achievement.Name.c_str(), achievement.Id.c_str(),
                   static_cast<int32_t>( profile.AchievementsDone.size() ),
                   GetTable().size() );
    if ( bToast ) {
        loadIconsDir();
        toastQueue.push_back( &achievement );
        SaveProfile( "achievement unlocked" );
    }
    // bToast false (the migration) is saved once, by the caller.
}

void Achievements::requestUnlockFromCommandLine() {
    const char *pId = CmdLine::GetArgValue( "-achunlock" );
    if ( pId == nullptr || pId[0] == '\0' ) {
        return;
    }
    if ( GetPlayerProfile().Name.empty() ) {
        pendingCommandUnlock = pId; // tick retries once the profile is in
        return;
    }
    if ( StringCmpI( pId, "all" ) == 0 ) {
        unlockAll( true );
        return;
    }
    if ( const Achievement *pAchievement = FindAchievement( pId ) ) {
        loadIconsDir();
        unlock( *pAchievement, true );
    } else {
        OTDU_LOG_WARN( "Achievements: -achunlock: no achievement '%s'\n", pId );
    }
}

void Achievements::unlockAll( bool bToast ) {
    for ( const Achievement &achievement : GetTable() ) {
        if ( !IsUnlocked( achievement.Id.c_str() ) ) {
            unlock( achievement, bToast );
        }
    }
}

void Achievements::resetAll() {
    GetPlayerProfile().AchievementsDone.clear();
    GetPlayerProfile().Ach = AchievementStats();
    GetAchievements().bMigrated = false; // the next tick re-evaluates silently
    GetAchievements().toastQueue.clear();
    GetAchievements().toastAge = 0.0f;
    SaveProfile( "achievements reset" );
}

void Achievements::feedFreeRide( const AchievementsFeed &feed ) {
    PlayerProfile &profile = GetPlayerProfile();
    AchievementStats &stats = profile.Ach;
    if ( feed.DeltaTime <= 0.0f ) {
        return;
    }
    // Km driven: the vehicle odometer's delta (the per-car km is the car's
    // own).
    if ( feed.OdometerMetres >= 0.0f ) {
        if ( lastOdometer >= 0.0f && feed.OdometerMetres > lastOdometer ) {
            const float km = ( feed.OdometerMetres - lastOdometer ) / 1000.0f;
            stats.KmDriven += km;
            if ( feed.bCockpit ) {
                stats.CockpitKm += km;
            }
        }
        lastOdometer = feed.OdometerMetres;
    }
    // Reckless Driver: contacts with traffic cars are counted at the event
    // site (gm_freeride's traffic resolveCollision), not through the feed.
    // Aloha!: the island the drive is on.
    if ( feed.pIsland != nullptr && StringCmpI( feed.pIsland, "hawai" ) == 0 ) {
        stats.bBeenHawaii = true;
    }
    // Hard earned money: the FRIM gauge at its top level.
    if ( feed.RiskLevel >= 10 ) {
        stats.bFrimMaxLevel = true;
    }
    // Fast and Luxurious: 400 km/h held for 5 s.
    if ( feed.SpeedKmh >= 400.0f ) {
        speed400Timer += feed.DeltaTime;
        if ( speed400Timer >= 5.0f ) {
            stats.bDrove400kmh5s = true;
        }
    } else {
        speed400Timer = 0.0f;
    }
    // Kangaroo: a jump whose peak stood 100 m over the take-off (the same
    // airborne tracker the FRIM's SAUT scoring uses, risk_driving.cpp).
    if ( !feed.bOnGround ) {
        if ( !bAirborne ) {
            bAirborne = true;
            takeoffY = feed.HeightY;
            peakY = feed.HeightY;
        }
        peakY = Max( peakY, feed.HeightY );
    } else if ( bAirborne ) {
        bAirborne = false;
        if ( peakY - takeoffY >= 100.0f ) {
            stats.bJumped100m = true;
            OTDU_LOG_INFO( "Achievements: jump of %.1f m\n", peakY - takeoffY );
        }
    }
}

void Achievements::terminate() {
    if ( gpRender != nullptr ) {
        for ( Icon &icon : icons ) {
            if ( icon.pTexture != nullptr ) {
                gpRender->getDevice().destroyTexture( icon.pTexture );
                icon.pTexture = nullptr;
            }
        }
    }
}

Achievements::Icon &Achievements::iconFor( const Achievement &achievement ) {
    const size_t index =
        static_cast<size_t>( &achievement - GetTable().data() );
    return icons[index];
}

void DrawAchievementToasts( Renderer2D &renderer ) {
    GetAchievements().drawToasts( renderer );
}

void Achievements::drawToasts( Renderer2D &renderer ) {
    if ( toastQueue.empty() ) {
        return;
    }
    const Achievement &achievement = *toastQueue.front();
    // The toast is its own begin/end block (the modes call it at the end of
    // their draw, whatever canvas state the panels left).
    renderer.begin( 1280.0f, 720.0f );
    // Up from below, and back down at the end (Open Bully's drawToast: no
    // fade, a pure slide).
    const float in = Clamp(
        Min( toastAge, kToastLife - toastAge ) / kToastSlide, 0.0f, 1.0f );
    const Font *pFontBold =
        gpFlash != nullptr ? gpFlash->getTitleFont() : nullptr;
    const Font *pFontText =
        gpFlash != nullptr ? gpFlash->getTextFont() : nullptr;
    const char *pName = achievement.Name.c_str();
    const char *pDesc = achievement.Desc.c_str();
    const float nameWidth =
        pFontBold != nullptr ? pFontBold->measureText( pName, 24.0f ) : 120.0f;
    const float descWidth =
        pFontText != nullptr ? pFontText->measureText( pDesc, 16.0f ) : 180.0f;
    const float wide =
        Max( 320.0f, Max( nameWidth + 105.0f, descWidth + 105.0f ) );
    const float x = ( renderer.getCanvasWidth() - wide ) * 0.5f;
    const float y = kToastRestY + ( 1.0f - in ) * kToastOffY;
    const float x1 = x + wide, y1 = y + kToastHeight;

    // The panel: a rounded rect, filled navy and outlined gold, through
    // drawTriangles (the HUD's arc idiom; there is no filled rounded rect in
    // the batcher). 6 segments per corner.
    constexpr float kRadius = 9.0f;
    constexpr float kBorder = 2.0f;
    constexpr int32_t kCornerSegments = 6;
    constexpr float kPi = 3.14159265f;
    struct Corner {
        float cx, cy, a0, a1;
    };
    const Corner corners[4] = {
        {x1 - kRadius, y + kRadius,  -kPi * 0.5f, 0.0f      },
        {x1 - kRadius, y1 - kRadius, 0.0f,        kPi * 0.5f},
        {x + kRadius,  y1 - kRadius, kPi * 0.5f,  kPi       },
        {x + kRadius,  y + kRadius,  kPi,         kPi * 1.5f},
    };
    const auto perimeter = [&]( float radius, std::vector<Vector2f> &out ) {
        out.clear();
        for ( const Corner &corner : corners ) {
            for ( int32_t i = 0; i < kCornerSegments; i++ ) {
                const float a =
                    corner.a0 + ( corner.a1 - corner.a0 ) *
                                    static_cast<float>( i ) /
                                    static_cast<float>( kCornerSegments );
                out.push_back( Vector2f( corner.cx + std::cos( a ) * radius,
                                         corner.cy + std::sin( a ) * radius ) );
            }
        }
    };
    std::vector<Vector2f> ring;
    // The fill: one fan from the panel's centre to the rounded outline.
    perimeter( kRadius, ring );
    {
        std::vector<Vertex2D> fan;
        fan.reserve( ring.size() * 3 );
        const float cx = ( x + x1 ) * 0.5f, cy = ( y + y1 ) * 0.5f;
        for ( size_t i = 0; i < ring.size(); i++ ) {
            const Vector2f &a = ring[i];
            const Vector2f &b = ring[( i + 1 ) % ring.size()];
            fan.push_back( { cx, cy, 0.0f, 0.0f, kToastFill } );
            fan.push_back( { a.x, a.y, 0.0f, 0.0f, kToastFill } );
            fan.push_back( { b.x, b.y, 0.0f, 0.0f, kToastFill } );
        }
        renderer.drawTriangles( nullptr, fan.data(),
                                static_cast<uint32_t>( fan.size() ) );
    }
    // The border: a thick line quad per outline segment (the gauge's `line`).
    perimeter( kRadius - kBorder * 0.5f, ring );
    {
        std::vector<Vertex2D> border;
        border.reserve( ring.size() * 6 );
        for ( size_t i = 0; i < ring.size(); i++ ) {
            const Vector2f &a = ring[i];
            const Vector2f &b = ring[( i + 1 ) % ring.size()];
            float dx = b.x - a.x, dy = b.y - a.y;
            const float length = std::sqrt( dx * dx + dy * dy );
            if ( length < 0.001f ) {
                continue;
            }
            const float nx = -dy / length * kBorder * 0.5f,
                        ny = dx / length * kBorder * 0.5f;
            border.push_back( { a.x + nx, a.y + ny, 0.0f, 0.0f, kToastGold } );
            border.push_back( { a.x - nx, a.y - ny, 0.0f, 0.0f, kToastGold } );
            border.push_back( { b.x + nx, b.y + ny, 0.0f, 0.0f, kToastGold } );
            border.push_back( { b.x + nx, b.y + ny, 0.0f, 0.0f, kToastGold } );
            border.push_back( { a.x - nx, a.y - ny, 0.0f, 0.0f, kToastGold } );
            border.push_back( { b.x - nx, b.y - ny, 0.0f, 0.0f, kToastGold } );
        }
        renderer.drawTriangles( nullptr, border.data(),
                                static_cast<uint32_t>( border.size() ) );
    }

    // The icon (Steam's own art, <dir>/<id>.jpg) or the gold circle fallback.
    Icon &icon = iconFor( achievement );
    if ( !icon.bTried && !iconDir.empty() ) {
        icon.bTried = true;
        std::vector<uint8_t> pixels;
        uint32_t width = 0, height = 0;
        if ( LoadImageFileRGBA( std::filesystem::u8path( iconDir ) /
                                    ( achievement.Id + ".jpg" ),
                                pixels, width, height ) &&
             width > 0 && height > 0 && gpRender != nullptr ) {
            icon.pTexture = gpRender->getTextureCache().createFromRGBA(
                width, height, pixels.data(), achievement.Id.c_str() );
        }
    }
    if ( icon.pTexture != nullptr ) {
        renderer.drawQuad( icon.pTexture,
                           Rect2D( x + 7.0f, y + 7.0f, 71.0f, 71.0f ),
                           Rect2D( 0.0f, 0.0f, 1.0f, 1.0f ), 0xffffffffu );
    } else {
        // The reference's fallback: a gold disc where the icon would be.
        const float cx = x + 7.0f + 35.5f, cy = y + 7.0f + 35.5f;
        constexpr float kRadius2 = 27.5f;
        constexpr int32_t kFan = 24;
        Vertex2D disc[kFan * 3];
        for ( int32_t i = 0; i < kFan; i++ ) {
            const float a0 = kPi * 2.0f * static_cast<float>( i ) /
                             static_cast<float>( kFan );
            const float a1 = kPi * 2.0f * static_cast<float>( i + 1 ) /
                             static_cast<float>( kFan );
            disc[i * 3 + 0] = { cx, cy, 0.0f, 0.0f, kToastGold };
            disc[i * 3 + 1] = { cx + std::cos( a0 ) * kRadius2,
                                cy + std::sin( a0 ) * kRadius2, 0.0f, 0.0f,
                                kToastGold };
            disc[i * 3 + 2] = { cx + std::cos( a1 ) * kRadius2,
                                cy + std::sin( a1 ) * kRadius2, 0.0f, 0.0f,
                                kToastGold };
        }
        renderer.drawTriangles( nullptr, disc, kFan * 3 );
    }

    // The rows: the gold kicker, the white name, the pale description.
    if ( pFontBold != nullptr ) {
        renderer.drawText( pFontBold, "ACHIEVEMENT UNLOCKED", x + 90.0f,
                           y + 11.0f, 16.0f, kToastGold );
        renderer.drawText( pFontBold, pName, x + 90.0f, y + 31.0f, 24.0f,
                           kToastName );
    }
    if ( pFontText != nullptr ) {
        renderer.drawText( pFontText, pDesc, x + 90.0f, y + 61.0f, 16.0f,
                           kToastDesc );
    }
    renderer.end();
}
