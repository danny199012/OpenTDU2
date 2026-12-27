#pragma once

#include "game/gs_base.h"

#include <deque>
#include <string>
#include <vector>

class Font;
class Renderer2D;
struct GPUTexture;

// The achievements of the Steam release (steamcommunity.com/stats/9930/
// achievements, 57 rows read 2026-11-27), popped as Bully: Anniversary
// Edition-style "ACHIEVEMENT UNLOCKED" toasts over the game (the owner asked
// for the same look; no gamerscore — name, description and icon only). The
// definitions table and the trigger rules live in achievements.cpp; the spec
// is docs/re/achievements_spec.md.
//
// The service is one of the game's own services (ticked every frame, before
// the mode): it evaluates the triggers against the profile, unlocks
// idempotently, saves, and queues the toasts. The modes call
// DrawAchievementToasts(renderer) at the end of their draw so the toast floats
// over everything (Steam pops it over menus too). Icons are loose files under
// <userdata>/achievements/ (never committed: NOTICE §6 — no game art in the
// repo), fetched by tools/achievements_fetch.py; a missing icon draws a gold
// circle, like the reference does without one.
struct Achievement {
    enum class Kind : uint8_t {
        Locked, // online / casino-social, or a mode the port does not have yet
        Stat,  // a lifetime counter of PlayerProfile::Ach reached the threshold
        Event, // a DBRewardXP event was earned (PlayerProfile::EventsDone)
        Predicate // a named rule over the profile + the database (evaluateRule)
    };
    std::string Id;   // the slug the save lists (achievements = <id>,...)
    std::string Name; // the Steam display name, verbatim
    std::string Desc; // the Steam description, verbatim (their typos included)
    Kind Trigger = Kind::Locked;
    int32_t Stat = 0; // Kind::Stat: the eAchStat (threshold in the .cpp)
    const char *pEvent = nullptr; // Kind::Event: the DBRewardXP _event
    const char *pRule = nullptr;  // Kind::Predicate: the evaluateRule name
};

// The lifetime counters the Stat triggers read (PlayerProfile::Ach). They are
// the achievement-facing stats the retail save keeps in its StatisticsData
// section (docs/re/savegame_spec.md); the port adds its own.
enum class eAchStat : int32_t {
    KmDriven = 0,   // float km, the odometer deltas of the free ride
    CockpitKm,      // float km driven in a cockpit camera
    MoneySpent,     // $ spent (the wallet's decreases)
    ClothesChanges, // clothes bought, closet changes, haircuts
    MissionsDone,   // quests / duels / story drives won
    Impacts,        // contacts with traffic cars (Reckless Driver)
    FrimBanked,     // $ banked with the FRIM gauge (Easy Money)
    Count
};

// The per-frame gameplay state the counters accrue from. GMFreeRide fills it
// each tick (the FRIM frame + the HUD state); everything else derives in tick.
struct AchievementsFeed {
    float DeltaTime = 0.0f;
    float SpeedKmh = 0.0f;
    float OdometerMetres = -1.0f; // < 0: this frame adds nothing
    bool bCockpit = false;
    bool bOnGround = true;
    float HeightY = 0.0f;          // the car's y (the jump tracker)
    const char *pIsland = nullptr; // "ibiza" / "hawai" (nullptr: unchanged)
    int32_t RiskLevel = -1;        // the FRIM level this frame (-1: none)
};

class Achievements : public GameSystem {
public:
    const char *getName() const override { return "Service : Achievements"; }
    bool initialize( TestDriveGameInstance *pInstance ) override;
    void tick( float deltaTime ) override;
    void terminate() override;

    void feedFreeRide( const AchievementsFeed &feed );

    // -achunlock <id|all>: force an unlock (the test hook, like -tattooshop).
    void requestUnlockFromCommandLine();

    // The developer panel's rows (cheats.cpp).
    void unlockAll( bool bToast );
    void resetAll();

    // The toast. Call from a mode's draw, after everything else (topmost).
    void drawToasts( Renderer2D &renderer );

    static const std::vector<Achievement> &GetTable();
    static bool IsUnlocked( const char *pId );

private:
    void evaluate( bool bToast );
    void unlock( const Achievement &achievement, bool bToast );
    void loadIconsDir();
    struct Icon {
        GPUTexture *pTexture = nullptr;
        bool bTried = false; // load attempted (a missing file is not retried)
    };
    Icon &iconFor( const Achievement &achievement );

    std::deque<const Achievement *> toastQueue;
    float toastAge = 0.0f;
    std::vector<Icon> icons; // parallel to GetTable()
    std::string iconDir;     // "" = not resolved yet

    // The pending -achunlock (the profile loads after the services).
    std::string pendingCommandUnlock;

    // The migration: a save without the achievements key unlocks everything
    // already true silently, once (no toast flood on the first load).
    bool bMigrated = false;

    // The transient trackers (not persisted; a session restart re-derives).
    int64_t lastWallet = -1;
    float lastOdometer = -1.0f;
    float speed400Timer = 0.0f;
    bool bAirborne = false;
    float takeoffY = 0.0f, peakY = 0.0f;

public:
    // The toast's look: Open Bully's drawToast (the Bully AE reference), in
    // the 1280x720 canvas (the 1440p numbers halved).
    static constexpr float kToastHeight = 85.0f;
    static constexpr float kToastLife = 4.0f;
    static constexpr float kToastSlide = 0.3f;
    static constexpr float kToastRestY = 560.0f; // panel top, fully in
    static constexpr float kToastOffY = 160.0f;  // how far below it starts
};

Achievements &GetAchievements();

// The table row of an id ("kangaroo"), null when unknown.
const Achievement *FindAchievement( const char *pId );
// The toast over the game; the modes call this at the end of draw().
void DrawAchievementToasts( Renderer2D &renderer );
