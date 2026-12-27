#include "shared.h"
#include "game/skill_levels.h"
#include "interior_walk.h"

#include "audio/frontend_music.h"
#include "audio/frontend_audio.h"
#include "render/gs_render.h"
#include "filesystem/gs_file.h"
#include "flash/flash_player.h"
#include "flash/gs_flash.h"
#include "flash/flash_localization.h"
#include "game/world_clock.h"
#include "game/freeride/weather_cycle.h"
#include "game/clothes_shop.h"
#include "game/car_shop.h"
#include "game/house_shop.h"
#include "game/spots/house_furniture.h"
#include "game/freeride/tuner.h"
#include "game/freeride/tuner_parts.h"
#include "game/freeride/sticker_bank.h"
#include "render/image_file.h"
#include "render/texture_cache.h"
#include <filesystem>
#include "game/freeride/surgery_menu.h"
#include "database/gs_database.h"
#include "game/player_profile.h"
#include "input/gs_input.h"
#include "system/cmd_line.h"

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <cctype>
#include <set>
#include <unordered_map>

static uint32_t AlbumRgba( uint32_t r, uint32_t g, uint32_t b, uint32_t a = 255 ) { return r | ( g << 8 ) | ( b << 16 ) | ( a << 24 ); }

// A photo's texture (loaded once, never destroyed: a texture a frame still uses hangs the device).
static GPUTexture *AlbumTexture( const std::string &file ) {
    static std::unordered_map<std::string, GPUTexture *> textures;
    auto found = textures.find( file );
    if ( found == textures.end() ) {
        std::vector<uint8_t> pixels;
        uint32_t width = 0, height = 0;
        GPUTexture *pLoaded = nullptr;
        if ( LoadImageFileRGBA( std::filesystem::path( file ), pixels, width, height ) && width > 0 && height > 0 ) {
            pLoaded = gpRender->getTextureCache().createFromRGBA( width, height, pixels.data(), file.c_str() );
        }
        found = textures.emplace( file, pLoaded ).first;
    }
    return found->second;
}


namespace {
// Walk camera Fov: the house walk value (cam_entree_xx, AVATAR_CHOICE) [INF:
// the interior's own walk camera Fov is not read].
constexpr float kWalkFov = 1.0472f;

bool Contains( const std::string &text, const char *pPart ) { return text.find( pPart ) != std::string::npos; }
} // namespace

std::string InteriorWalk::InteriorBankFor( const std::string &spotBank ) {
    if ( spotBank.size() < 2 || ( spotBank[0] != 'E' && spotBank[0] != 'e' ) ) {
        return "";
    }
    // Asked every frame for the spots around the car: one file probe per name.
    static std::unordered_map<std::string, std::string> cache;
    auto it = cache.find( spotBank );
    if ( it != cache.end() ) {
        return it->second;
    }
    // ETATTOO: OpenTDU2's tattoo studio spot (map_screen.cpp) walks into the clinic's room.
    if ( _stricmp( spotBank.c_str(), "ETATTOO" ) == 0 ) {
        cache[spotBank] = InteriorBankFor( "ESUR_A" );
        return cache[spotBank];
    }
    // The bike dealerships are carried as building sites (EUC_BDCL / EUC_BDAS) in the base spot list; the
    // showroom of the data is ibd_cla (spots/bikedeal/bd_cla) [INF: the only bike dealer interior].
    if ( spotBank.size() >= 7 && _strnicmp( spotBank.c_str(), "EUC_BD", 6 ) == 0 ) {
        const std::string bikeBank = "interior/ibd_cla.bnk";
        const bool bThere = gpFile != nullptr && gpFile->fileExists( ( gpFile->getBankFolder() + bikeBank ).c_str() );
        cache[spotBank] = bThere ? bikeBank : std::string();
        return cache[spotBank];
    }
    // ETNR_*: the tuner-garage mod's spots (the overlay's spots.bin records,
    // docs/TUNER_MOD_PLAN.md 4). Its own interior when the mod generated one
    // (make_tuner_interior.py: the dark / neon / graffiti re-skin of the
    // tuning-shop room, under a NEW name so the shared vanilla bank - which
    // every retail ETUN_* shop walks into - stays untouched), else the same
    // shared bank every tuning shop uses (itun_a), like the bike dealers
    // share ibd_cla.
    if ( spotBank.size() >= 4 && _strnicmp( spotBank.c_str(), "ETNR", 4 ) == 0 ) {
        // ETNR_<L>: the room itnr_<l>.bnk of that letter first (the second
        // shop, ETNR_B, is the used-car-dealer room re-built as a workshop -
        // make_revyard_interior.py), then the first shop's itnr_a.
        std::string modBank = "interior/itnr_a.bnk";
        if ( spotBank.size() >= 6 && spotBank[4] == '_' ) {
            const std::string letterBank =
                std::string( "interior/itnr_" ) + static_cast<char>( std::tolower( static_cast<unsigned char>( spotBank[5] ) ) ) + ".bnk";
            if ( gpFile != nullptr && gpFile->fileExists( ( gpFile->getBankFolder() + letterBank ).c_str() ) ) {
                modBank = letterBank;
            }
        }
        const bool bModThere = gpFile != nullptr && gpFile->fileExists( ( gpFile->getBankFolder() + modBank ).c_str() );
        if ( bModThere ) {
            cache[spotBank] = modBank;
            return cache[spotBank];
        }
        const std::string tunerBank = "interior/itun_a.bnk";
        const bool bThere = gpFile != nullptr && gpFile->fileExists( ( gpFile->getBankFolder() + tunerBank ).c_str() );
        cache[spotBank] = bThere ? tunerBank : std::string();
        return cache[spotBank];
    }
    std::string name = spotBank.substr( 1 );
    std::transform( name.begin(), name.end(), name.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
    std::string bank = "interior/i" + name + ".bnk";
    if ( gpFile == nullptr || !gpFile->fileExists( ( gpFile->getBankFolder() + bank ).c_str() ) ) {
        bank.clear();
    }
    cache[spotBank] = bank;
    return bank;
}

std::string InteriorWalk::HouseBankFor( const std::string &spotBank, bool bGarage ) {
    // The house levels: EPH_<level>[_<id>...] -> lph_<level> / gph_<level>
    // (EPH_L3DI_5067I -> lph_l3di, its spots.bin truncation EPH_L3DI too;
    // docs/re/pool_interior_spec.md 4.1) [DATA: the file names].
    static std::unordered_map<std::string, std::string> cache;
    const std::string key = spotBank + ( bGarage ? ":g" : ":l" );
    auto it = cache.find( key );
    if ( it != cache.end() ) {
        return it->second;
    }
    std::string bank;
    if ( spotBank.size() > 4 && _strnicmp( spotBank.c_str(), "EPH_", 4 ) == 0 ) {
        size_t end = spotBank.find( '_', 4 ); // the level ends at the next '_' (or the end)
        if ( end == std::string::npos ) {
            end = spotBank.size();
        }
        bank = std::string( bGarage ? "interior/gph_" : "interior/lph_" ) + spotBank.substr( 4, end - 4 ) + ".bnk";
        std::transform( bank.begin(), bank.end(), bank.begin(),
                        []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        if ( gpFile == nullptr || !gpFile->fileExists( ( gpFile->getBankFolder() + bank ).c_str() ) ) {
            bank.clear();
        }
    }
    cache[key] = bank;
    return bank;
}

size_t InteriorWalk::placeDisplayCars( const std::vector<int32_t> &carIds, bool bOwned ) {
    if ( !bActive || CmdLine::HasArg( "-nodisplaycars" ) ) {
        return 0;
    }
    // Slot i -> PosCams[i] [INF: the order pairing; both lists are the
    // shop's own, the placing code is ENC].
    const std::vector<std::string> &posCams = scene.getShopPosCams();
    garageStickers.clear();
    size_t placed = 0;
    for ( size_t i = 0; i < carIds.size() && i < posCams.size(); i++ ) {
        CinematicCar::Desc desc;
        if ( posCams[i].empty() || !CinematicCar::DescFromDatabase( carIds[i], desc ) ) {
            OTDU_LOG_INFO( "InteriorWalk: podium %zu '%s': no description for car %d\n", i, posCams[i].c_str(), carIds[i] );
            continue;
        }
        // The one bike row (Default_Bike) wears the Ducati Diavel model (docs/re/bikes_spec.md): its own
        // bank holds a placeholder car.
        if ( desc.FileName == "Default_Bike" ) {
            desc.ModelBank = "diavel";
        }
        // Paint: podium i shows the car's DBCarsAndColors row i (wrapped), so
        // the showroom shows the colour range [INF: the showroom's choice is
        // ENC; row 0 is the colour the car's .2dm already carries, so all
        // row 0 would look unpainted]. -paintindex <n>: one row for every car.
        const int32_t numPaints = Max( 1, CinematicCar::CountDatabasePaints( carIds[i] ) );
        int32_t paintIndex = CmdLine::HasArg( "-paintindex" ) ? CmdLine::GetArgInt( "-paintindex", 0 )
                                                               : static_cast<int32_t>( i ) % numPaints;
        const PlayerProfile &owner = GetPlayerProfile();
        if ( bOwned ) {
            const auto ordered = owner.OwnedCarPaints.find( carIds[i] );
            paintIndex = ordered != owner.OwnedCarPaints.end() ? ordered->second : -1; // -1: the model's own colour
        }
        if ( scene.addDisplayCar( desc, posCams[i], paintIndex ) ) {
            placed++;
            if ( bOwned ) {
                if ( CinematicCar *pCar = scene.getDisplayCar( scene.getNumDisplayCars() - 1 ) ) {
                    const auto custom = owner.OwnedCarCustomPaints.find( carIds[i] );
                    if ( custom != owner.OwnedCarCustomPaints.end() ) {
                        pCar->applyCustomPaint( custom->second.Type, custom->second.Colour1, custom->second.Bicolour,
                                                custom->second.Colour2 );
                    }
                    const auto rims = owner.OwnedCarRimSizes.find( carIds[i] );
                    if ( rims != owner.OwnedCarRimSizes.end() && rims->second > 0 ) {
                        pCar->setRimDiameters( rims->second, rims->second );
                    }
                    // The tuner mod's spoiler this car was left with.
                    if ( TunerModEnabled() && ( GetTunerParts().load(), GetTunerParts().isTunerCar( carIds[i] ) ) ) {
                        const auto parts = owner.OwnedCarTunerParts.find( carIds[i] );
                        if ( parts != owner.OwnedCarTunerParts.end() ) {
                            GetTunerParts().applySaved( *pCar, carIds[i], parts->second.Parts );
                        }
                    }
                    // Its stickers: a canvas of its own (the room's other cars wear their own layouts).
                    const auto stickers = owner.OwnedCarStickers.find( carIds[i] );
                    if ( StickerBankCatalog::isEnabled() && stickers != owner.OwnedCarStickers.end() && !stickers->second.empty() ) {
                        GarageStickers entry;
                        entry.DisplayIndex = scene.getNumDisplayCars() - 1;
                        entry.Canvas = std::make_unique<StickerCanvas>();
                        std::vector<GPUTexture *> art;
                        StickerResolveArt( stickers->second, art );
                        entry.Canvas->setLayout( stickers->second, art );
                        garageStickers.push_back( std::move( entry ) );
                    }
                }
            }
            OTDU_LOG_INFO( "InteriorWalk:   car %d '%s' on %s\n", carIds[i], desc.FileName.c_str(), posCams[i].c_str() );
        } else {
            OTDU_LOG_WARN( "InteriorWalk: car %d '%s' could not be placed on %s\n", carIds[i], desc.FileName.c_str(),
                           posCams[i].c_str() );
        }
    }
    if ( placed == 0 && !carIds.empty() ) {
        std::string names;
        for ( const std::string &name : posCams ) {
            names += " '" + name + "'";
        }
        OTDU_LOG_INFO( "InteriorWalk: no display car placed; the shop's podium names:%s\n", names.c_str() );
    }
    OTDU_LOG_INFO( "InteriorWalk: %zu display car(s) of %zu, %zu place(s) in the shop\n", placed, carIds.size(),
                   posCams.size() );
    return placed;
}

size_t InteriorWalk::placeRoomCars() {
    if ( !bActive || CmdLine::HasArg( "-noroomcars" ) || gpFile == nullptr || gpDatabase == nullptr ) {
        return 0;
    }
    const std::string roomPath = InteriorBankFor( spotBank );
    const size_t slash = roomPath.find_last_of( "/\\" );
    std::string stem = roomPath.substr( slash == std::string::npos ? 0 : slash + 1 );
    stem = stem.substr( 0, stem.find( '.' ) );
    std::vector<uint8_t> list;
    if ( !gpFile->loadFile( ( "interior/cars_" + stem + ".txt" ).c_str(), list ) ) {
        return 0;
    }
    const std::string text( list.begin(), list.end() );
    size_t placed = 0, pos = 0;
    while ( pos < text.size() ) {
        size_t end = text.find( '\n', pos );
        if ( end == std::string::npos ) {
            end = text.size();
        }
        std::string line = text.substr( pos, end - pos );
        pos = end + 1;
        if ( line.empty() || line[0] == '#' ) {
            continue;
        }
        char posCam[64] = {}, fileName[128] = {};
        int paint = 0;
        if ( sscanf( line.c_str(), "%63s %127s %d", posCam, fileName, &paint ) < 2 ) {
            continue;
        }
        if ( scene.isPosCamTaken( posCam ) ) {
            continue; // the player's car stands here
        }
        CarPhysicsData data;
        CinematicCar::Desc desc;
        if ( !gpDatabase->findCarPhysics( fileName, data ) || !CinematicCar::DescFromDatabase( data.CarId, desc ) ) {
            OTDU_LOG_WARN( "InteriorWalk: room car '%s' is not in the database\n", fileName );
            continue;
        }
        const int32_t numPaints = Max( 1, CinematicCar::CountDatabasePaints( data.CarId ) );
        if ( scene.addDisplayCar( desc, posCam, paint % numPaints ) ) {
            placed++;
            OTDU_LOG_INFO( "InteriorWalk: room car '%s' on %s (paint %d)\n", fileName, posCam, paint );
        }
    }
    return placed;
}

CinematicCar *InteriorWalk::placeStickerCar( int32_t carId ) {
    if ( !bActive || scene.getNumDisplayCars() > 0 ) {
        return scene.getDisplayCar( 0 );
    }
    CinematicCar::Desc desc;
    if ( !CinematicCar::DescFromDatabase( carId, desc ) ) {
        return nullptr;
    }
    for ( const std::string &posCam : scene.getShopPosCams() ) {
        if ( !posCam.empty() && scene.addDisplayCar( desc, posCam, -1 ) ) {
            OTDU_LOG_INFO( "InteriorWalk: sticker car %d on %s\n", carId, posCam.c_str() );
            return scene.getDisplayCar( 0 );
        }
    }
    OTDU_LOG_WARN( "InteriorWalk: the sticker room has no car place (%zu PosCams)\n", scene.getShopPosCams().size() );
    return nullptr;
}

bool InteriorWalk::previewCar( int32_t carId, int32_t paintIndex ) {
    return bActive && scene.focusDisplayCar( carId, paintIndex );
}

void InteriorWalk::endPreview() {
    if ( bActive && state == eState::Walk ) {
        walk.resume( scene );
    }
}

int32_t InteriorWalk::findNearDisplayCar( float radius ) const {
    if ( !bActive ) {
        return -1;
    }
    const Vector3f position = walk.getPosition();
    float best = radius * radius;
    int32_t nearest = -1;
    for ( size_t i = 0; i < scene.getNumDisplayCars(); i++ ) {
        Vector3f carPosition;
        int32_t carId = -1;
        if ( !scene.getDisplayCarInfo( i, carPosition, carId ) ) {
            continue;
        }
        const float dx = carPosition.x - position.x;
        const float dz = carPosition.z - position.z;
        const float d = dx * dx + dz * dz;
        if ( d < best ) {
            best = d;
            nearest = static_cast<int32_t>( i );
        }
    }
    return nearest;
}

int32_t InteriorWalk::getDisplayCarCarId( int32_t index ) const {
    Vector3f position;
    int32_t carId = -1;
    return index >= 0 && scene.getDisplayCarInfo( static_cast<size_t>( index ), position, carId ) ? carId : -1;
}

void InteriorWalk::showMessage( const std::string &text ) {
    if ( bActive ) {
        scene.showTutorial( text );
    }
}

bool InteriorWalk::enter( const std::string &bank, const std::string &island ) {
    exit();
    const std::string path = InteriorBankFor( bank );
    if ( path.empty() ) {
        OTDU_LOG_WARN( "InteriorWalk: no interior bank for spot '%s'\n", bank.c_str() );
        return false;
    }
    return loadRoom( path, bank, false, nullptr, island );
}

bool InteriorWalk::enterHouse( const HouseRow &house, bool bToGarage, const std::string &island ) {
    exit();
    livingBank = HouseBankFor( house.SpotName, false );
    garageBank = HouseBankFor( house.SpotName, true );
    if ( livingBank.empty() || ( bToGarage && garageBank.empty() ) ) {
        OTDU_LOG_WARN( "InteriorWalk: no %s bank for house '%s'\n", bToGarage ? "garage" : "living",
                       house.SpotName.c_str() );
        return false;
    }
    bHouse = true;
    houseSpot = house.SpotName;
    if ( CmdLine::HasArg( "-logfurniture" ) ) {
        GetFurniture();
    }
    houseIsland = island;
    // The living interior is placed in the house frame (its nodes stand at
    // the house spot, y 31..36 m - pool_interior_spec.md 4.2); the garage is
    // its own space (x -23..14, y 0..4).
    // The living room streams its island around it by default (glm session
    // 71 - the owner's "when inside the exterior didn't seem to be loaded",
    // docs/re/houses_spec.md 5.1); loadRoom's -nointeriorworld restores the
    // closed-room A/B, and the garage stays its own space either way.
    const std::string roomIsland = bToGarage ? std::string() : island;
    if ( !loadRoom( bToGarage ? garageBank : livingBank, bToGarage ? std::string() : house.SpotName, bToGarage,
                    nullptr, roomIsland ) ) {
        bHouse = false;
        houseSpot.clear();
        houseIsland.clear();
        return false;
    }
    OTDU_LOG_INFO( "InteriorWalk: house '%s' -> %s room, island '%s'%s\n", house.SpotName.c_str(),
                   bInGarage ? "garage" : "living", roomIsland.c_str(),
                   bInGarage ? " (the garage is its own space: no world)" :
                               ( roomIsland.empty() ? " (closed room: no island)"
                                                    : ( CmdLine::HasArg( "-nointeriorworld" )
                                                            ? " (world streaming off: -nointeriorworld)"
                                                            : " (world streamed around the room)" ) ) );
    if ( bInGarage ) {
        placeGarageCars();
        applyTestAim();
    }
    return true;
}

bool InteriorWalk::loadRoom( const std::string &path, const std::string &houseSpotName, bool bGarageRoom,
                             const char *pWalkCamera, const std::string &island ) {
    walkCamera = pWalkCamera != nullptr ? pWalkCamera : std::string();
    // A closed room (the FIRST_WM garage setup): the house living room in
    // its house spot's frame; a shop in its spot's frame with the island
    // streamed around it - the view out of its windows (-nointeriorworld:
    // the room back at the island origin, no world). The house rooms keep
    // their verified closed-room frame.
    IntroCinematic::Setup setup;
    setup.Bank = path;
    setup.HouseSpot = _stricmp( houseSpotName.c_str(), "ETATTOO" ) == 0 ? std::string( "ESUR_A" ) : houseSpotName; // the tattoo studio spot shows the clinic's street out of the windows
    // The house rooms are the retail HOME.vmf's (living_in / garage_in, the
    // dressing, diary and garage pages; houses_spec.md 10); -nohomeui
    // keeps the generic INTRO walk screen (the A/B).
    bHomeUi = bHouse && !CmdLine::HasArg( "-nohomeui" );
    if ( bHomeUi ) {
        setup.UiMovie = "home";
    }
    // The sticker shop rooms run SHOPSCAR.vmf's stickers page (st_open ->
    // st_stop; the seller's A opens its menu) [DATA]; -nostickerui keeps the
    // native PaintMenu (the A/B).
    bStickUi = !bHouse && _strnicmp( houseSpotName.c_str(), "ESTICK", 6 ) == 0 && !CmdLine::HasArg( "-nostickerui" );
    // The avatar shops' rooms run SHOPSAVATAR.vmf's own pages (surgeon /
    // hairdresser / clothes_shop root labels [DATA]); -nosurgeryui keeps the
    // native SurgeryMenu (the A/B).
    // ESUR clinics -> "surgeon", EHD hairdressers -> "hairdresser", EAS clothes shops -> "clothes_shop".
    // The tuning shops (ETUN_*) run SHOPSCAR.vmf's car_tuner page (label
    // after_mkt -> tuner_stop; the seller's A is ItemType('valid') -> OpenTuner)
    // [DATA]; -notuneui keeps the native TuningMenu (the A/B).
    bTuneUi = !bHouse && _strnicmp( houseSpotName.c_str(), "ETUN", 4 ) == 0 && !CmdLine::HasArg( "-notuneui" );
    avatarLabel.clear();
    if ( !bHouse && !bStickUi && !CmdLine::HasArg( "-nosurgeryui" ) ) {
        if ( _strnicmp( houseSpotName.c_str(), "ESUR", 4 ) == 0 || _stricmp( houseSpotName.c_str(), "ETATTOO" ) == 0 ) {
            avatarLabel = "surgeon";
        } else if ( ( _strnicmp( houseSpotName.c_str(), "EHD", 3 ) == 0 || _strnicmp( houseSpotName.c_str(), "EHAIR", 5 ) == 0 ) &&
                   !CmdLine::HasArg( "-nohairui" ) ) { // -nohairui: the native ClothesMenu (A/B)
            avatarLabel = "hairdresser";
        } else if ( _strnicmp( houseSpotName.c_str(), "EAS", 3 ) == 0 && !CmdLine::HasArg( "-noclothesui" ) ) { // -noclothesui: the native ClothesMenu (A/B)
            avatarLabel = "clothes_shop";
        }
    }
    bAvatarUi = !avatarLabel.empty();
    // The racing schools (ERS_A / ERS_B / ERS_C) run R_SCHOOL.vmf's own
    // school_wm walk screen: the same cursor + low bar as INTRO's wm_home,
    // but LowBarText names the tutor ("Licenses", DBLoc common 1975) and the
    // door ("Exit School?", 1996) - the retail prompts over the instructor
    // and the exit [DATA: the movie's LowBarText, R_SCHOOL.vmf f0].
    bSchoolUi = !bHouse && !bStickUi && !bTuneUi && !bAvatarUi &&
                _strnicmp( houseSpotName.c_str(), "ERS_", 4 ) == 0 && !CmdLine::HasArg( "-noschoolwalkui" );
    bWalkInput = true;
    bLeaveRequested = false;
    if ( bStickUi || bTuneUi ) {
        setup.UiMovie = "shopscar";
    } else if ( bAvatarUi ) {
        setup.UiMovie = "shopsavatar";
    } else if ( bSchoolUi ) {
        setup.UiMovie = "r_school";
    }
    setup.HouseIsland = island;
    // The tuner garage's rooms walk in at NIGHT (the mod's dark / neon /
    // graffiti re-skin, make_tuner_interior.py): the same forced-preset knob
    // -cineweather uses - the night game weather dims the room's sun, flips
    // the baked lightmap to its night half and raises the neon strength.
    // Every other room resets it (the member is per room, not per mode).
    scene.setForcedWeather( !bHouse && _strnicmp( houseSpotName.c_str(), "ETNR", 4 ) == 0 ? "23.20" : "" );
    setup.ExteriorBank.clear();
    setup.ExteriorPrefix.clear();
    setup.bWorld = false;
    setup.bInterior = true;
    setup.bStreamWorld = !island.empty() && !CmdLine::HasArg( "-nointeriorworld" );
    // The tuner mod's second shop (ETNR_B, the dealer room) is a CLOSED room:
    // it stands on arbitrary ground, so the streamed island's trees and grass
    // grew through its floor (the dealer's real spots sit on cleared pads).
    // ETNR_A (the windowless tuning-shop room) keeps the stream. -nointeriorworld
    // is the same switch for every room.
    if ( !bHouse && _strnicmp( houseSpotName.c_str(), "ETNR_", 5 ) == 0 && houseSpotName.size() >= 6 &&
         houseSpotName[5] != 'A' && houseSpotName[5] != 'a' ) {
        setup.bStreamWorld = false;
    }
    // The house living room in its island (the retail house presentation, the
    // AVATAR_CHOICE party house setup): the spot exterior bank draws the shell
    // around the room (the caravan body, the garage building, the plot) and
    // the island streams with the bWorld law (per-frame streaming, the ocean)
    // - the world out of the windows, and the yard is walkable to the Garage
    // volume (lph_l0c's sits 14 m out across the plot, outside the room's
    // .shk floors). The garage room keeps its own closed frame (it stands at
    // the island origin, not at the house spot).
    if ( bHouse && !bGarageRoom && !island.empty() && !CmdLine::HasArg( "-nointeriorworld" ) ) {
        const size_t slash = path.find_last_of( "/\\" );
        const size_t start = slash != std::string::npos ? slash + 1 : 0;
        // lph_l0c.bnk -> l0c (the level part of the house banks, HouseBankFor).
        const size_t dot = path.find( '.', start );
        std::string level = path.substr( start + 4, ( dot != std::string::npos ? dot : path.size() ) - start - 4 );
        std::transform( level.begin(), level.end(), level.begin(),
                        []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        setup.ExteriorBank = "islands/" + island + "/exterior/eph_" + level + ".bnk";
        if ( gpFile == nullptr || !gpFile->fileExists( ( gpFile->getBankFolder() + setup.ExteriorBank ).c_str() ) ) {
            OTDU_LOG_WARN( "InteriorWalk: no exterior bank '%s' (the room keeps its bare frame)\n",
                           setup.ExteriorBank.c_str() );
            setup.ExteriorBank.clear();
        }
        setup.bWorld = true;
    }
    // The house's MyTDUHouse choices replace the authored furniture models.
    std::unordered_map<std::string, std::string> choices;
    if ( bHouse && !bGarageRoom ) {
        const std::string prefix = houseSpot + ":";
        for ( const auto &choice : GetPlayerProfile().FurnitureChoices ) {
            if ( choice.first.compare( 0, prefix.size(), prefix ) == 0 ) {
                choices[choice.first.substr( prefix.size() )] = choice.second;
            }
        }
    }
    scene.setFurnitureChoices( std::move( choices ) );
    furnitureSelectables.clear();
    furnitureEdit = FurnitureEdit();
    myHouseMode = false;
    scene.setCommandCallback(
        [this]( const std::string &command, const std::string &args ) { onUiCommand( command, args ); } );
    scene.setGeneralCommandCallback(
        [this]( const std::string &command, const std::string &args ) { onUiCommand( command, args ); } );
    if ( !scene.load( setup ) ) {
        OTDU_LOG_WARN( "InteriorWalk: '%s' could not be loaded\n", path.c_str() );
        scene.unload();
        return false;
    }
    // The tuner mod's own props for this room (interior/props_<bank>.txt, e.g.
    // props_itnr_b.txt: make_revyard_props.py's lifts, racks and neon bars).
    if ( !bHouse && _strnicmp( houseSpotName.c_str(), "ETNR", 4 ) == 0 ) {
        const size_t slash = path.find_last_of( "/\\" );
        std::string stem = path.substr( slash == std::string::npos ? 0 : slash + 1 );
        const size_t dot = stem.find( '.' );
        stem = stem.substr( 0, dot );
        const size_t placed = scene.loadRoomProps( ( "interior/props_" + stem + ".txt" ).c_str(), "interior/props/" );
        if ( placed > 0 ) {
            OTDU_LOG_INFO( "InteriorWalk: %zu room props from props_%s.txt\n", placed, stem.c_str() );
        }
    }
    spotBank = houseSpotName.empty() ? path : houseSpotName;
    bActive = true;
    if ( bStickUi || bAvatarUi || bTuneUi ) {
        // The sticker pages poll their loading flag from an onEnterFrame.
        scene.getUi().setEnterFrameHandlers( true );
    }
    if ( bHouse && !bGarageRoom ) {
        addFurnitureSelectables();
        // The saved walls / floors of this house.
        const PlayerProfile &profile = GetPlayerProfile();
        for ( int32_t type = 1; type <= 2; type++ ) {
            auto it = profile.FurnitureChoices.find( houseSpot + ":" + SurfaceKey( type ) );
            if ( it != profile.FurnitureChoices.end() && !it->second.empty() ) {
                scene.applyRoomMaterial( SurfacePrefix( type ), it->second );
            }
        }
    }
    bInGarage = bGarageRoom;
    bRoomSwapped = false; // the swap that loads this room sets it after loadRoom
    // The yard walk (the streamed living room): where the room's .shk has no
    // floor (outside the room), the island under the plot is the ground, and
    // the world's obstacles push the body - the sector statics around the spot
    // (fences, trunks, the camping ground; the roads are floor, not wall: the
    // sphere bottom rides kStepUp above the feet, so any surface within the
    // step height never touches it) and the exterior bank's own triangles (the
    // caravan shell, the garage building). The step / drop bounds are
    // WalkMode's own (walk_mode.cpp kStepUp / kMaxDrop).
    if ( setup.bWorld && !bGarageRoom && !island.empty() ) {
        exteriorCollision = HavokCollision();
        scene.collectExteriorCollisionTriangles( exteriorCollision.Vertices, exteriorCollision.Indices );
        worldCollision.clear();
        worldCollision.setIsland( island.c_str() );
        worldCollision.setHeightFunction( [this]( float x, float z, float fromY, float &outHeight ) {
            // The carve-aware ground (EdenWorld::getGroundHeight): the height
            // the drive physics stands on, tunnel / bridge bores included.
            return scene.getWorld().getGroundHeight( x, z, fromY, outHeight );
        } );
        {
            Vector3f lo( 1e9f, 1e9f, 1e9f ), hi( -1e9f, -1e9f, -1e9f );
            for ( const Vector3f &v : exteriorCollision.Vertices ) {
                lo = Vector3f( Min( lo.x, v.x ), Min( lo.y, v.y ), Min( lo.z, v.z ) );
                hi = Vector3f( Max( hi.x, v.x ), Max( hi.y, v.y ), Max( hi.z, v.z ) );
            }
            OTDU_LOG_INFO( "InteriorWalk: exterior collision bounds (%.1f %.1f %.1f) - (%.1f %.1f %.1f)\n", lo.x, lo.y, lo.z,
                           hi.x, hi.y, hi.z );
        }
        const Vector3f spotPosition = scene.getSceneOrigin().getTranslation();
        worldCollision.streamAround( spotPosition, 1 );
        OTDU_LOG_INFO( "InteriorWalk: yard collision: %zu exterior triangle(s), %zu sector triangle(s) around (%.0f, %.0f)\n",
                       exteriorCollision.Indices.size() / 3, worldCollision.getNumTriangles(), spotPosition.x,
                       spotPosition.z );
        walk.setWorldHook( [this]( Vector3f &body, const Vector3f &bodyPrevious, float &outFloorY ) {
            const Matrix4x4f &origin = scene.getSceneOrigin();
            const Matrix4x4f originInverse = origin.inverse();
            Vector3f islandBody = origin.transformPoint( body );
            const Vector3f islandPrevious = origin.transformPoint( bodyPrevious );
            const float startY = islandBody.y;
            // The sector statics: the deepest contact per round, a few rounds
            // (the same resolve law the drive's chassis uses).
            for ( int i = 0; i < 4; i++ ) {
                VehicleWorldCollision::Contact contact;
                if ( !worldCollision.sphereContact( islandBody, 0.3f, contact, &islandPrevious ) ) {
                    break;
                }
                islandBody += contact.Normal * contact.Depth;
            }
            // The exterior bank's own walls (the caravan shell, the garage
            // building): the walk radius is WalkMode's kRadius.
            islandBody = ResolveSphereHavokCollision( exteriorCollision, islandBody, 0.3f, 4 );
            // A wall / glass push is horizontal: a thin pane met at an edge resolved UPWARD and lifted the body
            // onto the roof (owner: "walked into some glass ... pushed me on to the roof"). The step-up to
            // real stairs is the ground search below, not this push.
            if ( islandBody.y > startY + 0.02f ) {
                islandBody.y = startY + 0.02f;
            }
            // The ground under the pushed body (the terrain, the roads, the
            // deck of the exterior bank); the rotation is about Y only, so
            // the height maps straight down.
            const float feetY = islandBody.y - 0.7f; // kStepUp + kRadius above the feet
            float height = 0.0f;
            const bool bGround = scene.getSurfaceHeight( islandBody.x, islandBody.z, feetY + 0.4f, height ) &&
                                 height >= feetY - 2.0f;
            body = originInverse.transformPoint( islandBody );
            // Wading: how deep the pool water is over this ground.
            float water = 0.0f;
            wadeDepth = 0.0f;
            if ( bGround && scene.getWaterSurfaceHeight( islandBody.x, islandBody.z, height + 3.0f, water ) ) {
                wadeDepth = Max( 0.0f, water - height );
            }
            static bool bWasWading = false;
            if ( ( wadeDepth > 0.05f ) != bWasWading ) {
                bWasWading = wadeDepth > 0.05f;
                OTDU_LOG_INFO( "InteriorWalk: %s the pool (water %.2f m over the ground)\n", bWasWading ? "wading in" : "out of", wadeDepth );
            }
            if ( !bGround ) {
                return false;
            }
            outFloorY = height - origin.getTranslation().y;
            return true;
        } );
    } else {
        walk.setWorldHook( nullptr );
        wadeDepth = 0.0f;
    }
    // The player avatar (the .sce actor "Avatar" of the shop cinematics).
    const PlayerProfile &profile = GetPlayerProfile();
    scene.setPlayerAvatar( profile.AvatarConfig.empty() ? "AVT_Male_Intro" : profile.AvatarConfig );

    // The shop's life: the looping cinematics (M_LIFE_HOSTESS, M_LIFE_MUSIC,
    // M_LOOP, M_INT_LOOP ...) run in the background; M_INTRO / M_INTRO_I is
    // the entry shot [INF: the names; the spot code that starts them is
    // ENC]. The house banks: C_LIFE / C_LIFE_VENTILO loop (C_MYLIFE is a
    // movie, not an idle); the entry shot is C_INTRO (C_FIRST_INTRO_I in the
    // studio bank).
    introName.clear();
    std::string names;
    for ( const std::string &name : scene.getCinematicNames() ) {
        names += " " + name;
        if ( bHouse ? name.rfind( "C_LIFE", 0 ) == 0 : ( Contains( name, "LIFE" ) || Contains( name, "LOOP" ) ) ) {
            scene.playBackground( name, true );
        } else if ( !bHouse && introName.empty() && Contains( name, "INTRO" ) ) {
            introName = name;
        }
    }
    if ( bHouse ) {
        for ( const std::string &name : scene.getCinematicNames() ) {
            if ( name == "C_INTRO" || name == "C_FIRST_INTRO_I" ) {
                introName = name;
                break;
            }
        }
        if ( introName.empty() ) {
            for ( const std::string &name : scene.getCinematicNames() ) {
                if ( Contains( name, "INTRO" ) ) {
                    introName = name;
                    break;
                }
            }
        }
    }
    // ETNR_* rooms are workshops: a re-purposed dealer room's hostess desk
    // (selectable type 1, the car seller) becomes the tuner seller (23).
    if ( !bHouse && _strnicmp( houseSpotName.c_str(), "ETNR", 4 ) == 0 ) {
        const size_t remapped = scene.remapSelectableType( 1, 23 );
        if ( remapped > 0 ) {
            OTDU_LOG_INFO( "InteriorWalk: %zu car-seller desk(s) of '%s' serve as the tuner seller\n", remapped, path.c_str() );
        }
    }
    if ( CmdLine::HasArg( "-logroomcams" ) ) {
        for ( const std::string &camName : scene.getEntityCameraNames() ) {
            OTDU_LOG_INFO( "InteriorWalk: room camera '%s'\n", camName.c_str() );
        }
    }
    const auto &selectables = scene.getSelectables();
    OTDU_LOG_INFO( "InteriorWalk: '%s' (%s): cinematics%s; start camera '%s'; %zu selectables\n", spotBank.c_str(),
                   path.c_str(), names.c_str(), scene.getFirstPersonCamera().c_str(), selectables.size() );
    for ( const IntroCinematic::Volume &volume : selectables ) {
        OTDU_LOG_INFO( "InteriorWalk:   selectable '%s' type %d '%s' at (%.2f, %.2f, %.2f)\n", volume.Name.c_str(),
                       volume.SelectableType, volume.SelectableString.c_str(), volume.Center.x, volume.Center.y,
                       volume.Center.z );
    }
    // The house entry shot plays ONCE per house and profile - the owner:
    // "everytime you enter it seems to replay the caravan scene". The key is the
    // room bank's name (lph_l0c / gph_l0c), so the houses sharing a bank share
    // the entry. Shops keep replaying theirs; -replayhouseintro forces one,
    // -nointeriorintro disables them all.
    bool bIntroSeen = false;
    std::string introKey;
    if ( bHouse && path.size() > 4 ) {
        const size_t slash = path.find_last_of( '/' );
        introKey = path.substr( slash == std::string::npos ? 0 : slash + 1 );
        introKey = introKey.substr( 0, introKey.size() - 4 ); // ".bnk"
        const std::vector<std::string> &seen = GetPlayerProfile().SeenHouseIntros;
        bIntroSeen = std::find( seen.begin(), seen.end(), introKey ) != seen.end();
        if ( bIntroSeen && !introName.empty() && !CmdLine::HasArg( "-replayhouseintro" ) ) {
            OTDU_LOG_INFO( "InteriorWalk: '%s': '%s' already played - straight to the walk "
                           "(-replayhouseintro replays it)\n",
                           introKey.c_str(), introName.c_str() );
            introName.clear();
        }
    }
    if ( !introName.empty() && !CmdLine::HasArg( "-nointeriorintro" ) && scene.playMain( introName ) ) {
        state = eState::Intro;
        if ( bHouse && !bIntroSeen && !introKey.empty() ) {
            PlayerProfile &profile = GetPlayerProfile();
            profile.SeenHouseIntros.push_back( introKey );
            SaveProfile( "house intro seen" );
        }
    } else {
        startWalk( walkCamera.c_str() );
    }
    // The place's own music (the retail frontend music of this shop / house).
    updateMusic();
    return true;
}

void InteriorWalk::updateMusic() {
    if ( gpFrontEndMusic == nullptr || !bActive ) {
        return;
    }
    if ( bHouse ) {
        // The living room plays the house's own track (EPH_L2E_0345I ->
        // EPH_L2E -> PlayerHouse02.wav). The shipped musics folder has no
        // garage wav (the table's GARAGE entry has no file), so the living
        // track keeps playing in the garage instead of cutting to silence.
        std::string key = houseSpot;
        const size_t underscore = key.find_last_of( '_' );
        if ( underscore != std::string::npos && underscore + 1 < key.size() &&
             isdigit( static_cast<unsigned char>( key[underscore + 1] ) ) ) {
            key = key.substr( 0, underscore ); // the spot's own name (EPH_L2E)
        }
        gpFrontEndMusic->playKey( key, 0.8f ); // music sits under the room
        return;
    }
    // A shop: the table's interior entry (ECD_FERR -> ECD_FERRI), else the
    // spot's own key.
    gpFrontEndMusic->playForSpot( spotBank, 1.0f );
}

bool InteriorWalk::takeLeaveRequest() {
    const bool bRequested = bLeaveRequested;
    bLeaveRequested = false;
    return bRequested;
}

bool InteriorWalk::playWinScene() {
    if ( !bActive || !scene.hasCinematic( "C_WIN_LICENSE" ) || !scene.playMain( "C_WIN_LICENSE" ) ) {
        return false;
    }
    scene.takePhotoFlashes();
    introName = "C_WIN_LICENSE";
    state = eState::Intro;
    bWinScene = true;
    bWinSceneEnded = false;
    scene.setCameraOverride( nullptr );
    scene.useMainCamera();
    OTDU_LOG_INFO( "InteriorWalk: '%s': licence win scene C_WIN_LICENSE\n", spotBank.c_str() );
    return true;
}

bool InteriorWalk::takeWinSceneEnded() {
    const bool bEnded = bWinSceneEnded;
    bWinSceneEnded = false;
    return bEnded;
}

bool InteriorWalk::takePhotoFlash() {
    return scene.takePhotoFlashes() > 0;
}

bool InteriorWalk::tookRoomSwap() {
    const bool bSwapped = bRoomSwapped;
    bRoomSwapped = false;
    return bSwapped;
}

void InteriorWalk::placeGarageCars() {
    // The owned cars on the garage bank's Entity__ShopData slots (D_CAR_01..)
    // [INF: the pairing; the retail garage stores the cars itself].
    // The garage of THIS house: the cars it was left with (HouseGarageCars), not every car the player owns.
    placeDisplayCars( houseSpot.empty() ? GetPlayerProfile().OwnedCars : HouseGarageCars( houseSpot ), true );
}

void InteriorWalk::exit() {
    if ( !bActive ) {
        return;
    }
    // Out of the place: its music fades away (the kiosk / street is quiet).
    if ( gpFrontEndMusic != nullptr ) {
        gpFrontEndMusic->stop();
    }
    garageStickers.clear();
    scene.setCameraOverride( nullptr );
    walk.setWorldHook( nullptr );
    worldCollision.clear();
    exteriorCollision = HavokCollision();
    scene.unload();
    bActive = false;
    bWinScene = false;
    bHouse = false;
    bInGarage = false;
    bStickUi = false;
    bTuneUi = false;
    bAvatarUi = false;
    bWalkInput = true;
    bLeaveRequested = false;
    bDialogOpen = false;
    OTDU_LOG_INFO( "InteriorWalk: left '%s'\n", spotBank.c_str() );
    spotBank.clear();
    houseIsland.clear();
}

void InteriorWalk::startWalk( const char *pPreferredCamera ) {
    if ( walk.isInSelfView() ) {
        walk.endSelfView( scene ); // a room swap restarts the walk cleanly
    }
    bEmoteWasPlaying = false;
    scene.stopMain();
    // Entity__FirstPerson StartCamera; a bank without one starts at its
    // first walk / entry camera [INF]. A room swap names the door camera it
    // came through (the living room's cam_entree_garage).
    std::string camera = pPreferredCamera != nullptr ? pPreferredCamera : std::string();
    if ( camera.empty() ) {
        camera = scene.getFirstPersonCamera();
    } else {
        Vector3f position;
        Quaternionf heading;
        if ( !scene.getEntityCameraLocal( camera, position, heading ) ) {
            camera = scene.getFirstPersonCamera();
        }
    }
    if ( camera.empty() ) {
        for ( const char *pName : { "cam_walkmode", "cam_entree" } ) {
            Vector3f position;
            Quaternionf heading;
            if ( scene.getEntityCameraLocal( pName, position, heading ) ) {
                camera = pName;
                break;
            }
        }
    }
    if ( camera.empty() || !walk.start( scene, camera, kWalkFov ) ) {
        OTDU_LOG_WARN( "InteriorWalk: no walk start camera in '%s'\n", spotBank.c_str() );
    }
    // INTRO walk-mode screen: the reticle and the selection labels
    // (/:SelItemType "exit", "carseller" ...), as in the house walk. The
    // house rooms: HOME.vmf's living_in / garage_in.
    if ( bStickUi ) {
        // SHOPSCAR's sticker shop page: WhatPage "stickers", the title bar and
        // the cursor, then st_stop (the walk waits for the seller's A).
        bWalkInput = true;
        scene.getUi().setVariableNumber( "/:IsBike", 0.0 );
        scene.getUi().gotoLabel( "/", "st_open", true );
    } else if ( bTuneUi ) {
        // SHOPSCAR's tuner page: after_mkt sets WhatPage "car_tuner", sends afmk and
        // opens the title bar and the cursor, then tuner_stop (the walk waits for the
        // tuner's A) [DATA].
        bWalkInput = true;
        scene.getUi().setVariableNumber( "/:IsBike", 0.0 );
        scene.getUi().gotoLabel( "/", "after_mkt", true );
    } else if ( bAvatarUi ) {
        // SHOPSAVATAR's surgeon page: the title bar and the cursor, then
        // surgeon_stop (the walk waits for the surgeon's A) [DATA].
        bWalkInput = true;
        scene.getUi().gotoLabel( "/", avatarLabel.c_str(), true );
    } else if ( bHomeUi ) {
        homePage.clear();
        scene.getUi().setVariableBool( "/:InGarage", bInGarage );
        scene.getUi().gotoLabel( "/", bInGarage ? "garage_in" : "living_in", true );
    } else if ( bSchoolUi ) {
        // R_SCHOOL's school_wm: the frame stops, sets _root.Input and owns the
        // walk cursor + the low bar ("Licenses" over the tutor, "Exit School?"
        // over the door; the game's A still comes through the walk) [DATA].
        bWalkInput = true;
        scene.getUi().gotoLabel( "/", "school_wm", true );
    } else {
        scene.getUi().gotoLabel( "/", "wm_home", true );
    }
    state = eState::Walk;
    applyTestAim();
}

void InteriorWalk::applyTestAim() {
    // -walkaim <selectable type / name>: face that selectable from 1.4 m (a scripted
    // run presses it without steering the reticle). The first walk only.
    static bool bAimed = false;
    if ( state != eState::Walk ) {
        return;
    }
    if ( const char *pAim = CmdLine::GetArgValue( "-walkaim" ) ) {
        // "car": next to the first display car (the garage pick, the dealer
        // spec card).
        Vector3f carPosition;
        int32_t carId = -1;
        if ( !bAimed && _stricmp( pAim, "car" ) == 0 && scene.getDisplayCarInfo( 0, carPosition, carId ) ) {
            bAimed = true;
            Vector3f away = walk.getPosition() - carPosition;
            away.y = 0.0f;
            away = away.normalized();
            Vector3f eye = carPosition + away * 2.2f;
            eye.y = walk.getPosition().y;
            walk.placeLooking( scene, eye, carPosition );
            OTDU_LOG_INFO( "InteriorWalk: -walkaim car: next to car %d\n", carId );
        }
        if ( !bAimed ) {
            for ( const IntroCinematic::Volume &volume : scene.getSelectables() ) {
                if ( _stricmp( volume.SelectableString.c_str(), pAim ) != 0 && _stricmp( volume.Name.c_str(), pAim ) != 0 ) {
                    continue;
                }
                bAimed = true;
                Vector3f away = walk.getPosition() - volume.Center;
                away.y = 0.0f;
                away = away.normalized();
                Vector3f eye = volume.Center + away * 1.4f;
                eye.y = walk.getPosition().y;
                walk.placeLooking( scene, eye, volume.Center );
                OTDU_LOG_INFO( "InteriorWalk: -walkaim '%s': looking at '%s'\n", pAim, volume.Name.c_str() );
                break;
            }
        }
    }
}

// The emotes (docs/re/emotes_spec.md), the same law as the FIRST_WM walk:
// X toggles the self view, 1..8 the slots, the view returns at the clip end;
// -emote <label> plays one on the walk start (headless tests).
void InteriorWalk::updateEmotes( float deltaTime ) {
    // -emote <label>: play once on the walk start; before the self view gate
    // (it is what starts the view).
    static const char *pAutoEmote = CmdLine::GetArgValue( "-emote" );
    if ( pAutoEmote != nullptr && !bAutoEmotePlayed ) {
        bAutoEmotePlayed = true;
        const int32_t index = IntroCinematic::findPlayerEmote( pAutoEmote );
        if ( index >= 0 ) {
            if ( !scene.isPlayerEmoteActive() ) {
                walk.startSelfView( scene );
            }
            scene.playPlayerEmote( index );
        } else {
            OTDU_LOG_WARN( "EMOTE: -emote '%s' is not one of the slots\n", pAutoEmote );
        }
    }
    // The emote key + the retail wheel movie (WalkMode::updateEmoteWheel).
    if ( walk.updateEmoteWheel( scene, deltaTime ) ) {
        bEmoteWasPlaying = false;
        return;
    }
    if ( !walk.isInSelfView() ) {
        bEmoteWasPlaying = false;
        return;
    }
    const int32_t emoteCount = static_cast<int32_t>( IntroCinematic::getPlayerEmotes().size() );
    for ( int32_t i = 0; i < emoteCount && i < 9; i++ ) {
        if ( gpInput->wasKeyPressed( static_cast<SDL_Scancode>( SDL_SCANCODE_1 + i ) ) ) {
            scene.playPlayerEmote( i );
            break;
        }
    }
    const bool bPlaying = scene.isPlayerEmotePlaying();
    if ( bEmoteWasPlaying && !bPlaying ) {
        walk.endSelfView( scene );
    }
    bEmoteWasPlaying = bPlaying;
}

InteriorWalk::eResult InteriorWalk::tick( float deltaTime ) {
    if ( !bActive ) {
        return eResult::None;
    }
    // The press that skips the intro is not reused by the walk.
    bool bConsumed = false;
    if ( state == eState::Intro && !bWinScene && ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ||
                                                   gpInput->wasPressed( eInputAction::IA_MenuBack ) ) ) {
        scene.skipMain();
        bConsumed = true;
    }
    scene.tick( deltaTime );
    if ( bLeaderOpen ) {
        leaderTime += deltaTime;
    }
    if ( bMediaOpen ) {
        mediaPlayer.tick( deltaTime );
        mediaToastTimer = Max( 0.0f, mediaToastTimer - deltaTime );
        updateMediaWeather();
        updateMediaNews( false );
        if ( bMediaCloseRequested ) {
            bMediaCloseRequested = false;
            closeMedia();
        }
    }
    for ( const std::string &name : scene.takeEndEvents() ) {
        if ( state == eState::Intro && name == introName ) {
            if ( bWinScene ) {
                bWinScene = false;
                bWinSceneEnded = true;
            }
            startWalk( walkCamera.c_str() );
        }
    }
    if ( state != eState::Walk ) {
        return eResult::None;
    }
    if ( bDialogOpen ) {
        // GENERAL dialog_box key catchers: 13 -> A(), 8 -> B() [DATA].
        if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
            const bool bTaken = scene.getGeneral().sendKey( 13 );
            OTDU_LOG_INFO( "InteriorWalk: dialog A taken %d (Input '%s')\n", bTaken ? 1 : 0,
                           scene.getGeneral().getVariable( "/:Input" ).c_str() );
        }
        if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
            scene.getGeneral().sendKey( 8 );
        }
        return eResult::None;
    }
    if ( bHouse && bInGarage && !houseSpot.empty() ) {
        // A house garage: X / M opens the car-move panel (cars between the owned houses garages).
        if ( garageMove.isOpen() ) {
            garageMove.tick( deltaTime );
            // The room shows the moved cars when it loads again (placeDisplayCars has no re-place; a live re-place left
            // the old cars standing with the new ones).
            garageMove.takeMoved();
            return eResult::None;
        }
        if ( homePage.empty() && ( gpInput->wasPressed( eInputAction::IA_MenuOption1 ) || gpInput->wasKeyPressed( SDL_SCANCODE_M ) ) ) {
            garageMove.open( houseSpot );
            return eResult::None;
        }
    }
    if ( ( bStickUi || bAvatarUi || bTuneUi ) && !bWalkInput ) {
        // One of the movie's own pages is up (wmof): the pad drives it, the
        // walk and the exit are the movie's to give back (wmon).
        if ( scene.getMainName() == "C_HEAD" ) {
            // The surgeon's head view: the right stick / mouse swing the camera round the head (a half circle).
            scene.addHeadOrbit( -( gpInput->getMouseDeltaX() * 0.004f + gpInput->getRightStickX() * 2.0f * deltaTime ) );
        }
        routeHomeInput();
        return eResult::None;
    }
    if ( bMediaOpen ) {
        routeMediaInput();
        return eResult::None;
    }
    if ( !homePage.empty() ) {
        if ( walk.isInSelfView() ) {
            walk.update( scene, deltaTime, false ); // the closet's third-person camera follows the avatar
        }
        routeHomeInput();
        return eResult::None;
    }
    if ( pendingSurfaceEdit != 0 && myHouseMode ) {
        startSurfaceEdit( pendingSurfaceEdit );
        pendingSurfaceEdit = 0;
        return eResult::None;
    }
    if ( furnitureEdit.bActive ) {
        tickFurnitureEdit();
        return eResult::None;
    }
    // Wading: knee-deep water slows the walk, waist-deep halves it (-nowade = off).
    walk.setSpeedScale( CmdLine::HasArg( "-nowade" ) ? 1.0f : 1.0f - 0.5f * Clamp( wadeDepth / 1.0f, 0.0f, 1.0f ) );
    walk.update( scene, deltaTime, true );
    updateEmotes( deltaTime );
    if ( bConsumed ) {
        return eResult::None;
    }
    if ( ( bStickUi || bTuneUi ) && gpInput->wasPressed( eInputAction::IA_MenuBack ) && !walk.isInSelfView() ) {
        // The movie's own B (the "Exit the shop?" question, st_quit) [DATA].
        if ( !scene.getUi().invokeMethod( "/:Clip", "B", {} ) ) {
            // The tuner's page defines B() on the root timeline (tuner_stop) before any page sets /:Clip.
            scene.getUi().invoke( "/", "B", {} );
        }
        return eResult::None;
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
        if ( walk.isInSelfView() ) {
            // B in the self view goes back to first person, not out of the room.
            walk.endSelfView( scene );
            return eResult::None;
        }
        if ( myHouseMode ) {
            // "Quit MyTDUHouse" (the header's B prompt [DATA]): the movie's own
            // back, not the way out of the house.
            FlashPlayer &ui = scene.getUi();
            if ( !ui.sendKey( 8 ) ) {
                ui.invokeMethod( "/:Clip", "B", {} );
            }
            OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse quit\n" );
            return eResult::None;
        }
        return eResult::Leave;
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
        if ( walk.isInSelfView() ) {
            return eResult::None; // the selection is cleared in the self view
        }
        const char *pType = walk.getSelectedType( scene );
        OTDU_LOG_INFO( "InteriorWalk: validate on '%s'\n", pType );
        if ( myHouseMode && strcmp( pType, "furniture" ) == 0 ) {
            startFurnitureEdit( walk.getSelected() );
            return eResult::None;
        }
        if ( myHouseMode && *pType == '\0' ) {
            // Nothing under the reticle: the floor when looking down, else the
            // wall in front [INF: the retail wall / floor pick is ENC].
            startSurfaceEdit( walk.getForward().y < -0.45f ? 1 : 2 );
            return eResult::None;
        }
        if ( strcmp( pType, "exit" ) == 0 ) {
            return eResult::Leave;
        }
        if ( bStickUi && strcmp( pType, "npc_stickers" ) == 0 ) {
            // The seller: the movie's own A (ItemType valid -> StickersMenu).
            // ItemType('valid') is the page's A on the selected item (the
            // st_stop buttons only carry the selection keys) [DATA].
            scene.getUi().invoke( "/", "ItemType", { "valid" } );
            return eResult::None;
        }
        if ( bTuneUi && strcmp( pType, "npc_tuner" ) == 0 ) {
            // The tuner: the movie's own A (ItemType valid -> camn + OpenTuner) [DATA].
            scene.getUi().invoke( "/", "ItemType", { "valid" } );
            return eResult::None;
        }
        if ( bAvatarUi && ( strcmp( pType, "surgeon" ) == 0 || strcmp( pType, "hairdresser" ) == 0 || strcmp( pType, "goodies" ) == 0 ) ) {
            // The surgeon: the movie's own A (ItemType valid -> openMenuSurgeon) [DATA].
            // Bandaged: the retail refusal, text 4405 (surgery_spec.md 1.5).
            if ( strcmp( pType, "surgeon" ) == 0 && SurgeryMenu::IsBandaged() ) {
                const char *pText = gpDatabase != nullptr ? gpDatabase->getString( 4405 ) : nullptr;
                showMessage( pText != nullptr && *pText != 0 ? pText : "You still have your bandages!" );
                return eResult::None;
            }
            if ( strcmp( pType, "hairdresser" ) == 0 && SurgeryMenu::IsBandaged() ) {
                // text 7169: no hairdresser while the bandages are on
                const char *pText = gpDatabase != nullptr ? gpDatabase->getString( 7169 ) : nullptr;
                showMessage( pText != nullptr && *pText != 0 ? pText : "You still have your bandages!" );
                return eResult::None;
            }
            if ( strcmp( pType, "surgeon" ) == 0 && _stricmp( spotBank.c_str(), "ETATTOO" ) == 0 ) {
                return eResult::Shop; // OpenTDU2's tattoo studio spot: the desk opens the studio, not the face editor
            }
            scene.getUi().invoke( "/", "ItemType", { "valid" } );
            return eResult::None;
        }
        if ( bHouse ) {
            // The house rooms: the Garage selectable of the living room loads
            // the garage (your cars on its slots), the Living selectable of
            // the garage comes back. The other volumes are not wired.
            if ( strcmp( pType, "garage" ) == 0 && !bInGarage ) {
                if ( garageBank.empty() ) {
                    showMessage( "This house has no garage." );
                } else if ( loadRoom( garageBank, std::string(), true ) ) {
                    placeGarageCars();
                    applyTestAim();
                    bRoomSwapped = true;
                }
                return eResult::None;
            }
            if ( strcmp( pType, "living" ) == 0 && bInGarage && !livingBank.empty() ) {
                // Back through the garage door: its camera (the FpSelectable's
                // CameraFPEntryPoint, cam_entree_garage in every living bank
                // checked [DATA]) instead of the front-door one. The island
                // comes along (the yard the camera stands in is streamed).
                if ( loadRoom( livingBank, houseSpot, false, "cam_entree_garage", houseIsland ) ) {
                    bRoomSwapped = true;
                }
                return eResult::None;
            }
            if ( bHomeUi && ( strcmp( pType, "diary" ) == 0 || strcmp( pType, "dressing" ) == 0 ||
                              strcmp( pType, "billboard" ) == 0 ) ) {
                openHomePage( pType );
                return eResult::None;
            }
            if ( bHomeUi && strcmp( pType, "td_media" ) == 0 ) {
                openMedia();
                return eResult::None;
            }
            if ( strcmp( pType, "diary" ) == 0 || strcmp( pType, "dressing" ) == 0 ||
                 strcmp( pType, "td_media" ) == 0 || strcmp( pType, "billboard" ) == 0 ) {
                showMessage( "This is not wired yet." );
                return eResult::None;
            }
        }
        if ( *pType != '\0' ) {
            OTDU_LOG_INFO( "InteriorWalk: A on '%s'\n", pType );
            return eResult::Shop;
        }
    }
    return eResult::None;
}

FlashPlayer *InteriorWalk::getTuneUi() {
    return bActive && bTuneUi ? &scene.getUi() : nullptr;
}

FlashPlayer *InteriorWalk::getAvatarUi() {
    return bActive && bAvatarUi ? &scene.getUi() : nullptr;
}

void InteriorWalk::tickBackground( float deltaTime ) {
    if ( bActive ) {
        scene.tick( deltaTime );
    }
}

void InteriorWalk::renderOffscreen() {
    // The garage cars' sticker canvases: composite, bind to that car's paint materials once.
    if ( bActive && !garageStickers.empty() && gpRender != nullptr && gpRender->getEdenRenderer() != nullptr ) {
        for ( GarageStickers &entry : garageStickers ) {
            entry.Canvas->render( gpRender->getDevice(), gpRender->get2DRenderer() );
            if ( !entry.bBound && entry.Canvas->getTexture() != nullptr ) {
                if ( CinematicCar *pCar = scene.getDisplayCar( entry.DisplayIndex ) ) {
                    entry.bBound = pCar->bindStickerTexture( *gpRender->getEdenRenderer(), entry.Canvas->getTexture() ) > 0;
                }
            }
        }
    }
    if ( bActive ) {
        scene.renderOffscreen();
    }
}

void InteriorWalk::draw() {
    if ( bActive ) {
        scene.draw();
        walk.drawEmoteWheel( gpRender->get2DRenderer() );
        garageMove.draw( gpRender->get2DRenderer() );
        if ( bMediaOpen ) {
            mediaPlayer.draw( gpRender->get2DRenderer() );
            if ( mediaToastTimer > 0.0f && !mediaToast.empty() ) {
                Renderer2D &renderer = gpRender->get2DRenderer();
                const Font *pFont = gpFlash->getTitleFont();
                renderer.drawRect( Rect2D( 300.0f, 540.0f, 680.0f, 56.0f ), AlbumRgba( 14, 24, 44, 240 ) );
                renderer.drawRectOutline( Rect2D( 300.0f, 540.0f, 680.0f, 56.0f ), 2.0f, AlbumRgba( 120, 160, 220, 255 ) );
                renderer.drawText( pFont, mediaToast.c_str(), 640.0f, 556.0f, 22.0f, AlbumRgba( 255, 255, 255 ), eTextAlign::TA_Center );
            }
        }
        if ( bLeaderOpen && leaderTime > 2.0f ) {
            drawLeaderPanel( gpRender->get2DRenderer() );
        }
        if ( bLifeOpen ) {
            drawLifePanel( gpRender->get2DRenderer() );
        }
        if ( bAlbumOpen && albumZoom >= 0 && albumZoom < static_cast<int32_t>( albumFiles.size() ) ) {
            Renderer2D &renderer = gpRender->get2DRenderer();
            renderer.drawRect( Rect2D( 0.0f, 0.0f, 1280.0f, 720.0f ), AlbumRgba( 0, 0, 0, 215 ) );
            if ( GPUTexture *pTexture = AlbumTexture( albumFiles[static_cast<size_t>( albumZoom )] ) ) {
                renderer.drawRect( Rect2D( 118.0f, 48.0f, 1044.0f, 588.0f ), AlbumRgba( 235, 235, 235, 255 ) );
                renderer.drawQuad( pTexture, Rect2D( 126.0f, 56.0f, 1028.0f, 572.0f ), 0xFFFFFFFFu );
            }
        }
    }
}

// The avatar shops' head view (surgeon / hairdresser): the bank's own C_HEAD cinematic - the avatar in the chair and
// its close camera - plays under the menu, and the right stick / mouse swing the camera round the head
// [DATA: isur_a / ihd_b cinematics; C_HEAD has CinProps NoCamera but a camera track; INF: it is the preview shot].
void InteriorWalk::playHeadView( float distance ) {
    if ( CmdLine::HasArg( "-nosurgeryview" ) || !scene.hasCinematic( "C_HEAD" ) ) {
        return;
    }
    const bool bPlayed = scene.playMain( "C_HEAD" );
    EdenSceneView::Camera headShot;
    if ( const char *pCam = CmdLine::GetArgValue( "-surgcam" ); pCam != nullptr && scene.getEntityCamera( pCam, headShot ) ) {
        headShot.Near = 0.05f;
        scene.setCameraOverride( &headShot );
    } else {
        scene.setCameraOverride( nullptr );
        scene.clearMirrorPlayer(); // the walk body is mirror-only; C_HEAD's "Avatar" actor takes over
        scene.setHeadOrbit( true, distance );
        scene.useMainCamera();
    }
    OTDU_LOG_INFO( "InteriorWalk: head view C_HEAD -> %d\n", bPlayed ? 1 : 0 );
}

void InteriorWalk::onUiCommand( const std::string &command, const std::string &args ) {
    OTDU_LOG_INFO( "InteriorWalk: FSCommand %s %s (page '%s')\n", command.c_str(), args.c_str(), homePage.c_str() );
    if ( const char *pDump = CmdLine::GetArgValue( "-dumphomeclips" ); pDump != nullptr && command == pDump ) {
        scene.getUi().dumpClips( "/", CmdLine::GetArgInt( "-dumphomedepth", 6 ) ); // a page's clip tree at this FSCommand
    }
    if ( bStickUi || bAvatarUi || bTuneUi ) {
        FlashPlayer &ui = scene.getUi();
        if ( command == "wmof" || command == "camn" ) {
            // wmof FUN_0094fb30: walk off; camn FUN_00952300: the selected
            // item's camera - the seller's menu is up, the walk waits [INF].
            bWalkInput = false;
        } else if ( command == "wmon" ) {
            bWalkInput = true; // FUN_0094fb90: the selection cleared
            if ( scene.getMainName() == "C_HEAD" ) {
                scene.setHeadOrbit( false );
                startWalk( walkCamera.c_str() ); // the surgeon view ends with the menu: back to the walk camera
            }
            walk.clearSelection( scene );
        } else if ( command == "gofr" ) {
            bLeaveRequested = true;
        } else if ( bAvatarUi && command == "surg:cine:intr" ) {
            // The surgeon's A: retail plays the intro cinematic (C_OBSERVE) and then
            // calls the movie's openMenuSurgeon [DATA: surgeon_stop's script]; the
            // cinematic is not played yet, the menu opens straight away [INF].
            bWalkInput = false;
            playHeadView();
            if ( commandSink ) {
                commandSink( command, args ); // bind first: the invoke below sends surg:edit:open at once
            }
            ui.invoke( "/", "openMenuSurgeon", {} );
            return;
        } else if ( bAvatarUi && command == "hadr:open" ) {
            // The hairdresser's A: the movie waits for openMenuHairDresser (retail
            // plays C_BUY_HAIR first - not played yet [INF]).
            bWalkInput = false;
            playHeadView( 1.4f ); // the retail chair view is closer than the cinematic's own (~2.6 m) [INF: the 360 frame]
            if ( commandSink ) {
                commandSink( command, args );
            }
            ui.invoke( "/", "openMenuHairDresser", {} );
            return;
        } else if ( command == "dbxo" ) {
            FlashPlayer &general = scene.getGeneral();
            for ( const char *pVariable : { "/:Msg1Txt", "/:Msg2Txt", "/:Msg1Type", "/:Msg2Type", "/:YesNo" } ) {
                general.setVariable( pVariable, ui.getVariable( pVariable ) );
            }
            general.setVariable( "/:DialogBoxSource", bAvatarUi ? "SHOPSAVATAR" : "SHOPSCAR" );
            scene.setDialogBoxVisible( true );
            bDialogOpen = true;
            general.invoke( "/", "DialogBox", {} );
        } else if ( command == "dbxc" ) {
            FlashPlayer &general = scene.getGeneral();
            bDialogOpen = false;
            scene.setDialogBoxVisible( false );
            ui.setVariable( "/:PlayerAnswer", general.getVariable( "/:PlayerAnswer" ) );
            ui.invoke( "/", "DialogBox", {} );
        }
        if ( commandSink ) {
            commandSink( command, args );
        }
        // The clothes shop shares the house closet's dressing protocol (clin / neit / prit / seit) [DATA].
        if ( !( bAvatarUi && avatarLabel == "clothes_shop" ) ) {
            return;
        }
    } else if ( !bHomeUi ) {
        return;
    }
    FlashPlayer &ui = scene.getUi();
    PlayerProfile &profile = GetPlayerProfile();
    if ( command == "clin" ) {
        // The walk-in closet opened a category (HOME.vmf sets /:BtValid to
        // its key: "hats", "glasses", "tops" ... [DATA, read at run time])
        // and reads /:Nb_Items for its item strip (neit / prit page it, seit
        // picks; FSCommands of the dressing page [DATA]). The strip holds the
        // owned clothes of that body part for the avatar's sex [INF: the
        // retail closet content is ENC].
        const std::string key = ToLower( ui.getVariable( "/:BtValid" ) );
        closetPartType = 0;
        if ( key.find( "hat" ) != std::string::npos || key.find( "helmet" ) != std::string::npos ) {
            closetPartType = 5;
        } else if ( key.find( "glass" ) != std::string::npos ) {
            closetPartType = 2;
        } else if ( key.find( "top" ) != std::string::npos || key.find( "jacket" ) != std::string::npos ) {
            closetPartType = 7;
        } else if ( key.find( "bot" ) != std::string::npos || key.find( "pant" ) != std::string::npos ||
                    key.find( "trouser" ) != std::string::npos || key.find( "leg" ) != std::string::npos ) {
            closetPartType = 1;
        } else if ( key.find( "shoe" ) != std::string::npos ) {
            closetPartType = 6;
        } else if ( key.find( "glove" ) != std::string::npos ) {
            closetPartType = 4;
        }
        closetItems.clear();
        GetClothes(); // the DBClothe table (cached)
        const int32_t sex = PlayerClothesSex();
        // The free "No hat" / "Bare chest" row of the part first (the DEFAULT
        // brand, $0, M_NO_* files [DATA]): taking an item off.
        for ( const ClotheItem &item : GetClothes() ) {
            if ( item.PartType == closetPartType && item.Price == 0 && item.Brand.empty() &&
                 ( item.Sex == sex || sex == 0 ) && item.Name.compare( 0, 3, "No " ) == 0 ) {
                closetItems.push_back( item.Id );
                break;
            }
        }
        for ( const int32_t id : profile.OwnedClothes ) {
            const ClotheItem *pItem = FindClothe( id );
            if ( pItem != nullptr && pItem->PartType == closetPartType && ( pItem->Sex == sex || sex == 0 ) ) {
                closetItems.push_back( id );
            }
        }
        if ( bAvatarUi ) {
            // The shop sells its brand's stock of the part (not the owned list) [DATA: DBCarShop _clothesshopbrand].
            uint64_t brand = 0;
            for ( const CarShop &shop : GetCarShops() ) {
                if ( StringCmpI( shop.SpotName.c_str(), spotBank.c_str() ) == 0 && shop.ClothesBrand != 0 ) {
                    brand = shop.ClothesBrand;
                    break;
                }
            }
            closetItems.clear();
            for ( const ClotheItem &item : GetClothes() ) {
                if ( item.PartType == closetPartType && ( item.Sex == sex || sex == 0 ) && item.Price < 999999 &&
                     IsStockedAtAreaLevel( item.MinAreaLevel ) &&
                     ( brand != 0 ? item.BrandHashcode == brand : !item.Brand.empty() ) ) {
                    closetItems.push_back( item.Id );
                }
            }
        }
        closetIndex = 0;
        auto worn = profile.WornClothes.find( closetPartType );
        for ( size_t i = 0; worn != profile.WornClothes.end() && i < closetItems.size(); i++ ) {
            if ( closetItems[i] == worn->second ) {
                closetIndex = static_cast<int32_t>( i );
            }
        }
        ui.setVariableNumber( "/:Nb_Items", static_cast<double>( closetItems.size() ) );
        updateClosetItem();
        OTDU_LOG_INFO( "InteriorWalk: closet '%s' -> _parttype %d, %zu owned item(s)\n", key.c_str(), closetPartType,
                       closetItems.size() );
    } else if ( command == "neit" || command == "prit" ) {
        const int32_t count = static_cast<int32_t>( closetItems.size() );
        if ( count > 0 ) {
            closetIndex = ( closetIndex + ( command == "neit" ? 1 : count - 1 ) ) % count;
        }
        updateClosetItem();
    } else if ( command == "seit" || command == "buit" ) {
        if ( closetIndex >= 0 && closetIndex < static_cast<int32_t>( closetItems.size() ) ) {
            if ( bAvatarUi ) {
                // Shop: buy first (owned items are free to wear again).
                const int32_t id = closetItems[static_cast<size_t>( closetIndex )];
                const ClotheItem *pBuy = FindClothe( id );
                const bool bOwned = std::find( profile.OwnedClothes.begin(), profile.OwnedClothes.end(), id ) != profile.OwnedClothes.end();
                if ( pBuy != nullptr && !bOwned ) {
                    if ( profile.Money < pBuy->Price ) {
                        showMessage( "Not enough money" );
                        return;
                    }
                    profile.Money -= pBuy->Price;
                    profile.OwnedClothes.push_back( id );
                    OTDU_LOG_INFO( "InteriorWalk: clothes shop: bought %d '%s' for $%d (money now $%d)\n", id, pBuy->Name.c_str(), pBuy->Price,
                                   profile.Money );
                }
            }
            profile.WornClothes[closetPartType] = closetItems[static_cast<size_t>( closetIndex )];
            profile.Ach.ClothesChanges++; // the achievements' Fashion Victim
            const ClotheItem *pItem = FindClothe( closetItems[static_cast<size_t>( closetIndex )] );
            OTDU_LOG_INFO( "InteriorWalk: wearing %d '%s' (_parttype %d)\n", closetItems[static_cast<size_t>( closetIndex )],
                           pItem != nullptr ? pItem->Name.c_str() : "?", closetPartType );
            SaveProfile( "closet" );
            scene.refreshPlayerAvatar( profile.AvatarConfig.empty() ? "AVT_Male_Intro" : profile.AvatarConfig ); // the new clothes show now
        }
    } else if ( command == "came" && homePage == "dressing" ) {
        // The walk-in closet's camera: the avatar turns to face a third-person view so the worn clothes show
        // (retail's `came` = the dressing camera [DATA: sent right after mcou]).
        walk.startSelfView( scene, true );
    } else if ( command == "wmon" || command == "camf" || command == "avou" || command == "liin" ||
                command == "gain" ) {
        if ( walk.isInSelfView() && homePage == "dressing" ) {
            walk.endSelfView( scene );
        }
        // The page hands the walk back (the diary's Quit: wmon + camf; the
        // closet's root Back: avou + liin) [DATA: the FSCommands seen at run
        // time].
        if ( !homePage.empty() ) {
            OTDU_LOG_INFO( "InteriorWalk: HOME page '%s' closed (%s)\n", homePage.c_str(), command.c_str() );
            homePage.clear();
            walk.resume( scene );
        }
    } else if ( command == "dbxo" ) {
        // FUN_00d80ba0 'dbxo' (gm_shop.cpp): the source movie's dialog texts
        // copied to GENERAL, GENERAL DialogBox() [CODE].
        FlashPlayer &general = scene.getGeneral();
        for ( const char *pVariable : { "/:Msg1Txt", "/:Msg2Txt", "/:Msg1Type", "/:Msg2Type", "/:YesNo" } ) {
            general.setVariable( pVariable, ui.getVariable( pVariable ) );
        }
        general.setVariable( "/:DialogBoxSource", "HOME" );
        scene.setDialogBoxVisible( true );
        bDialogOpen = true;
        general.invoke( "/", "DialogBox", {} );
    } else if ( command == "dbxc" ) {
        // 'dbxc': GENERAL /:PlayerAnswer back to the source, its DialogBox().
        FlashPlayer &general = scene.getGeneral();
        bDialogOpen = false;
        scene.setDialogBoxVisible( false );
        ui.setVariable( "/:PlayerAnswer", general.getVariable( "/:PlayerAnswer" ) );
        ui.invoke( "/", "DialogBox", {} );
        OTDU_LOG_INFO( "InteriorWalk: dialog answer '%s'\n", general.getVariable( "/:PlayerAnswer" ).c_str() );
    } else if ( command == "phpa" || command == "phph" ) {
        // My Photos: the book asks for its pages (phpa) / moved the focus (phph) [DATA: seen at run time].
        if ( command == "phpa" ) {
            bAlbumOpen = true;
            albumShownPage = -1;
            albumFiles.clear();
            std::error_code error;
            if ( gpFile != nullptr ) {
                const std::filesystem::path folder = gpFile->getUserDataFolder() / "photos";
                for ( const auto &entry : std::filesystem::directory_iterator( folder, error ) ) {
                    const std::string name = entry.path().filename().string();
                    if ( name.compare( 0, 6, "photo_" ) == 0 && entry.path().extension() == ".png" ) {
                        albumFiles.push_back( entry.path().string() );
                    }
                }
                std::sort( albumFiles.begin(), albumFiles.end() );
            }
            OTDU_LOG_INFO( "InteriorWalk: My Photos: %zu photo(s)\n", albumFiles.size() );
        }
        updateAlbum( true );
    } else if ( command == "sndp:wrong" && bAlbumOpen && albumZoom < 0 ) {
        // Zoom (A) on a slot the movie thinks empty: its states are the photo-spot collection's (to_take / lost /
        // taken), so the game shows the picture itself [INF].
        if ( albumFocus >= 0 && albumFocus < static_cast<int32_t>( albumFiles.size() ) ) {
            albumZoom = albumFocus;
            bAlbumDeleteArmed = false;
            OTDU_LOG_INFO( "InteriorWalk: My Photos: zoom %d '%s'\n", albumZoom, albumFiles[static_cast<size_t>( albumZoom )].c_str() );
        }
    } else if ( command == "sndp:back" && bLeaderOpen ) {
        bLeaderOpen = false;
    } else if ( command == "sndp:valid" && homePage == "diary" ) {
        {
            const std::string where = scene.getUi().getVariable( "/diary/menu:wh_val" );
            if ( where.compare( 0, 5, "multi" ) == 0 ) {
                // An entry of the Leaderboards page: the movie shows "Connecting to server" (online ranking).
                bLeaderOpen = true;
                bLeaderIce = where == "multi_ice";
                leaderTime = 0.0f;
            }
        }
        if ( CmdLine::HasArg( "-logdiary" ) ) {
            FlashPlayer &diaryUi = scene.getUi();
            OTDU_LOG_INFO( "InteriorWalk: diary valid: wh_val '%s' val_bt '%s' menu '%s' sub '%s'\n",
                           diaryUi.getVariable( "/diary/menu:wh_val" ).c_str(), diaryUi.getVariable( "/diary/menu:val_bt" ).c_str(),
                           diaryUi.getVariable( "/diary:RootMenuPath" ).c_str(), diaryUi.getVariable( "/:BtValid" ).c_str() );
        }
    } else if ( command == "mylf:wait" ) {
        // MyTDULife: the retail book fills from the online profile server and sits on "loading" offline; the game
        // draws the local profile's own life summary over it [INF].
        bLifeOpen = true;
    } else if ( command == "mylf:clos" ) {
        bLifeOpen = false;
    } else if ( command == "phsp:phcl" ) {
        bAlbumOpen = false;
        albumZoom = -1;
    } else if ( command == "myhs:open" ) {
        // MyTDUHouse (the diary's furniture page): the walk with the
        // MyTDUHouse header [DATA]; the furniture choice itself is not wired.
        myHouseMode = true;
        // -surfaceedit floor|wall: straight into the floor / walls edit (a
        // scripted run, the reticle aside).
        if ( const char *pSurface = CmdLine::GetArgValue( "-surfaceedit" ) ) {
            pendingSurfaceEdit = _stricmp( pSurface, "floor" ) == 0 ? 1 : 2;
        }
        // -furnaim <slot>: face that furniture slot (a scripted run edits it).
        if ( const char *pSlot = CmdLine::GetArgValue( "-furnaim" ) ) {
            for ( const IntroCinematic::Volume &volume : scene.getSelectables() ) {
                if ( volume.SelectableString == "furniture" && _stricmp( volume.Name.c_str(), pSlot ) == 0 ) {
                    Vector3f away = walk.getPosition() - volume.Center;
                    away.y = 0.0f;
                    away = away.normalized();
                    Vector3f eye = volume.Center + away * 2.0f;
                    eye.y = walk.getPosition().y;
                    walk.placeLooking( scene, eye, volume.Center );
                    OTDU_LOG_INFO( "InteriorWalk: -furnaim: looking at '%s'\n", volume.Name.c_str() );
                    break;
                }
            }
        }
    } else if ( command.compare( 0, 5, "myhs:" ) == 0 && command != "myhs:open" ) {
        myHouseMode = false;
    }
}

void InteriorWalk::updateAlbum( bool bForce ) {
    // The book's slots are /diary/photo_book_content/book/photo1..4 (the movie's own path_photo); each has a `lure`
    // placeholder shape that takes the picture, `photo_name` is its caption, `/:num_page` / `/:nb_pages` the pager
    // [DATA: clip dump]. The page number is the movie's (PhNextPage / PhPrevPage move it).
    if ( !bAlbumOpen || gpRender == nullptr ) {
        return;
    }
    FlashPlayer &ui = scene.getUi();
    const int32_t count = static_cast<int32_t>( albumFiles.size() );
    const int32_t pages = Max( 1, ( count + 3 ) / 4 );
    int32_t page = atoi( ui.getVariable( "/:num_page" ).c_str() ) - 1;
    page = Clamp( page, 0, pages - 1 );
    for ( int32_t slot = 0; slot < 4; slot++ ) {
        const std::string value = ui.getVariable( "/diary/photo_book_content/book/photo" + std::to_string( slot + 1 ) + ":IsOn" );
        if ( value == "true" || value == "1" ) {
            albumFocus = page * 4 + slot;
        }
    }
    if ( !bForce && page == albumShownPage ) {
        return;
    }
    albumShownPage = page;
    ui.setVariable( "/:nb_pages", std::to_string( pages ) );
    ui.setVariable( "/:num_page", std::to_string( page + 1 ) );
    for ( int32_t slot = 0; slot < 4; slot++ ) {
        const std::string path = "/diary/photo_book_content/book/photo" + std::to_string( slot + 1 );
        const int32_t index = page * 4 + slot;
        GPUTexture *pTexture = nullptr;
        if ( index < count ) {
            const std::string &file = albumFiles[static_cast<size_t>( index )];
            pTexture = AlbumTexture( file );
            ui.setVariable( path + ":photo_name", std::filesystem::path( file ).stem().string() );
        } else {
            ui.setVariable( path + ":photo_name", std::string() );
        }
        ui.setBitmapOverride( path + "/lure", pTexture, 0.0f, 0.0f, 1.0f, 1.0f );
    }
    OTDU_LOG_INFO( "InteriorWalk: My Photos page %d/%d (%d photo(s))\n", page + 1, pages, count );
}

void InteriorWalk::drawLeaderPanel( Renderer2D &renderer ) {
    // The ranking lives on the Eden servers; after the retail "Connecting" wait the offline game lists the player's own
    // best times (licence tests / championship races, PlayerProfile::PassedTests) in its place [INF].
    const PlayerProfile &profile = GetPlayerProfile();
    const Font *pFont = gpFlash->getTitleFont();
    const float x0 = 300.0f, y0 = 150.0f, w = 680.0f, h = 400.0f;
    renderer.drawRect( Rect2D( x0, y0, w, h ), AlbumRgba( 18, 24, 32, 245 ) );
    renderer.drawRectOutline( Rect2D( x0, y0, w, h ), 2.0f, AlbumRgba( 190, 190, 190, 255 ) );
    renderer.drawRect( Rect2D( x0, y0, w, 52.0f ), AlbumRgba( 120, 36, 24, 255 ) );
    renderer.drawText( pFont, bLeaderIce ? "Instant challenges - server offline" : "Multiplayer challenges - server offline",
                       x0 + 20.0f, y0 + 10.0f, 26.0f, AlbumRgba( 255, 255, 255 ) );
    float y = y0 + 70.0f;
    if ( !bLeaderIce ) {
        renderer.drawText( pFont, "Multiplayer rankings need the Eden servers.", x0 + w * 0.5f, y + 90.0f, 22.0f,
                           AlbumRgba( 200, 200, 200 ), eTextAlign::TA_Center );
        return;
    }
    renderer.drawText( pFont, "Your best results", x0 + 30.0f, y, 22.0f, AlbumRgba( 255, 200, 120 ) );
    y += 36.0f;
    std::vector<std::pair<std::string, float>> records( profile.PassedTests.begin(), profile.PassedTests.end() );
    std::sort( records.begin(), records.end() );
    if ( records.empty() ) {
        renderer.drawText( pFont, "No records yet - finish a licence test or a race.", x0 + w * 0.5f, y + 60.0f, 20.0f,
                           AlbumRgba( 200, 200, 200 ), eTextAlign::TA_Center );
    }
    int32_t shown = 0;
    for ( const auto &record : records ) {
        if ( shown++ >= 9 ) {
            break;
        }
        char time[32];
        const int32_t tenths = static_cast<int32_t>( record.second * 10.0f + 0.5f );
        snprintf( time, sizeof( time ), "%d:%02d.%d", tenths / 600, ( tenths / 10 ) % 60, tenths % 10 );
        renderer.drawText( pFont, record.first.c_str(), x0 + 30.0f, y, 20.0f, AlbumRgba( 200, 200, 200 ) );
        renderer.drawText( pFont, time, x0 + w - 30.0f, y, 20.0f, AlbumRgba( 255, 255, 255 ), eTextAlign::TA_Right );
        y += 29.0f;
    }
}

void InteriorWalk::drawLifePanel( Renderer2D &renderer ) {
    const PlayerProfile &profile = GetPlayerProfile();
    const Font *pFont = gpFlash->getTitleFont();
    const float x0 = 300.0f, y0 = 130.0f, w = 680.0f, h = 440.0f;
    renderer.drawRect( Rect2D( x0, y0, w, h ), AlbumRgba( 18, 24, 32, 245 ) );
    renderer.drawRectOutline( Rect2D( x0, y0, w, h ), 2.0f, AlbumRgba( 190, 190, 190, 255 ) );
    renderer.drawRect( Rect2D( x0, y0, w, 52.0f ), AlbumRgba( 120, 36, 24, 255 ) );
    const std::string name = profile.Name.empty() ? std::string( "Player" ) : profile.Name;
    renderer.drawText( pFont, ( name + " - MyTDULife" ).c_str(), x0 + 20.0f, y0 + 10.0f, 28.0f, AlbumRgba( 255, 255, 255 ) );
    // The global level = the sum of the four skill levels, its title from DBPlayerLevel (pause_menu.cpp's law) [DATA].
    int32_t total = 0;
    int32_t globalLevel = 0;
    int32_t skillLevel[4] = { 1, 1, 1, 1 };
    for ( int32_t skill = 0; skill < 4; skill++ ) {
        total += profile.Points[skill];
        const std::vector<SkillLevel> &skillLevels = GetSkillLevels( skill );
        const int32_t at = Max( 0, FindSkillLevelIndex( skillLevels, profile.Points[skill] ) );
        skillLevel[skill] = at < static_cast<int32_t>( skillLevels.size() ) ? skillLevels[static_cast<size_t>( at )].Level : 1;
        globalLevel += skillLevel[skill];
    }
    std::string levelText = "Level " + std::to_string( globalLevel );
    std::string globalTitle;
    for ( const SkillLevel &level : GetGlobalLevels() ) {
        if ( level.Level <= globalLevel ) {
            globalTitle = level.Title;
        }
    }
    if ( !globalTitle.empty() ) {
        levelText += " - " + globalTitle;
    }
    struct Row { std::string Label, Value; };
    std::vector<Row> rows;
    rows.push_back( { "Level", levelText + " (" + std::to_string( total ) + " pts)" } );
    rows.push_back( { "Money", "$ " + std::to_string( profile.Money ) } );
    float totalKm = 0.0f;
    for ( const OwnedCar &car : profile.Garage ) {
        totalKm += car.Km;
    }
    char km[48];
    snprintf( km, sizeof( km ), "%.1f km (odometers)", totalKm );
    rows.push_back( { "Distance driven", km } );
    static const char *kSkill[4] = { "Racing", "Cruising", "Collection", "Social" };
    for ( int32_t skill = 0; skill < 4; skill++ ) {
        rows.push_back( { kSkill[skill], "Level " + std::to_string( skillLevel[skill] ) + " (" + std::to_string( profile.Points[skill] ) + " pts)" } );
    }
    rows.push_back( { "Cars owned", std::to_string( profile.OwnedCars.size() ) } );
    rows.push_back( { "Houses owned", std::to_string( profile.OwnedHouses.size() ) } );
    rows.push_back( { "Events done", std::to_string( profile.EventsDone.size() ) } );
    rows.push_back( { "Photo spots shot", std::to_string( profile.TakenPhotos.size() ) } );
    float y = y0 + 70.0f;
    for ( const Row &row : rows ) {
        renderer.drawText( pFont, row.Label.c_str(), x0 + 30.0f, y, 22.0f, AlbumRgba( 200, 200, 200 ) );
        renderer.drawText( pFont, row.Value.c_str(), x0 + w - 30.0f, y, 22.0f, AlbumRgba( 255, 255, 255 ), eTextAlign::TA_Right );
        y += 30.0f;
    }
    renderer.drawText( pFont, "Offline profile - the online MyTDULife needs the Eden servers", x0 + w * 0.5f, y0 + h - 34.0f, 16.0f,
                       AlbumRgba( 150, 150, 150 ), eTextAlign::TA_Center );
}

void InteriorWalk::openMedia() {
    // TDU Media (tdmedia.vmf): the retail "Test Drive Media" TV - channel tabs on the left, a weather / news list and a
    // details pane [DATA: frame labels media_in / in_channel / open / stop / close]. Offline there is no feed [INF].
    FlashMovie *pMovie = gpFlash->getMovie( "tdmedia" );
    if ( pMovie == nullptr || !mediaPlayer.load( pMovie ) ) {
        showMessage( "TDU Media is not available" );
        return;
    }
    // The channel tiles and news tabs the movie shows by flag [DATA: TDMedia.vmf initSquares / initTabs]: weather and news
    // always, the shopping channel when the store is reachable, the Hsys help page when the pack is installed.
    mediaPlayer.setVariableBool( "/:IsDLCChannel", true );
    for ( const char *pTab : { "IsNewsTutorial", "IsNewsGameProgress", "IsNewsVehicles", "IsNewsAvatar", "IsNewsFurnitures", "IsNewsStickers" } ) {
        mediaPlayer.setVariableBool( std::string( "/:" ) + pTab, true );
    }
    mediaPlayer.setVariable( "/:db_tdmedia", "1" );
    if ( CmdLine::HasArg( "-probedlc" ) ) {
        probeDlc();
    }
    ApplyFlashLocalization( mediaPlayer );
    mediaPlayer.setFSCommandCallback( [this]( const std::string &command, const std::string &args ) {
        OTDU_LOG_INFO( "InteriorWalk: TDU Media FSCommand %s %s\n", command.c_str(), args.c_str() );
        if ( const char *pDumpCommand = CmdLine::GetArgValue( "-dumpmediacmd" ); pDumpCommand != nullptr && command == pDumpCommand ) {
            mediaPlayer.dumpClips( "/", CmdLine::GetArgInt( "-dumpmediadepth", 6 ) );
        }
        if ( command == "tdmd:clos" ) {
            bMediaCloseRequested = true; // the movie closed itself: unload outside its own callback
        }
        if ( command == "tdmd:news:open" || command == "tdmd:cdlc:open" ) {
            bMediaNews = true;
            bMediaDlc = command == "tdmd:cdlc:open";
            newsTab.clear();
        }
        if ( command == "tdmd:cdlc:clos" ) {
            bMediaNews = false;
            bMediaDlc = false;
        }
        if ( command == "tdmd:news:clos" ) {
            bMediaNews = false;
            bMediaDlc = false;
        }
        if ( command.compare( 0, 10, "tdmd:news:" ) == 0 && command.size() > 5 && command.compare( command.size() - 5, 5, ":slct" ) == 0 && newsCursor >= 0 && newsCursor < static_cast<int32_t>( newsItems.size() ) ) {
            newsItems[static_cast<size_t>( newsCursor )].bTicked = !newsItems[static_cast<size_t>( newsCursor )].bTicked;
            newsSettle = 20;
        }
        if ( command.compare( 0, 10, "tdmd:news:" ) == 0 && command.size() > 5 && command.compare( command.size() - 5, 5, ":delt" ) == 0 ) {
            newsItems.erase( std::remove_if( newsItems.begin(), newsItems.end(), []( const NewsItem &item ) { return item.bTicked; } ), newsItems.end() );
            newsCursor = Clamp( newsCursor, 0, Max( 0, static_cast<int32_t>( newsItems.size() ) - 1 ) );
            newsTop = Clamp( newsTop, 0, Max( 0, static_cast<int32_t>( newsItems.size() ) - 6 ) );
            newsSettle = 20;
        }
        if ( command == "tdmd:weat:open" ) {
            bMediaWeather = true;
            mediaWeatherKey = -1;
        }
    } );
    walk.clearSelection( scene );
    mediaPlayer.gotoLabel( "/", "media_in", true );
    if ( const char *pDump = CmdLine::GetArgValue( "-dumpmedia" ) ) {
        mediaPlayer.dumpClips( "/", atoi( pDump ) );
    }
    bMediaOpen = true;
    if ( gpFrontEndMusic != nullptr ) {
        gpFrontEndMusic->playKey( "TDMEDIA", 1.0f ); // the TV's own track (sound/musics/tdumedia.wav) [DATA: fe_snd.bnk]
    }
    OTDU_LOG_INFO( "InteriorWalk: TDU Media opened\n" );
}

void InteriorWalk::updateMediaWeather() {
    // The Weather channel: six tiles (/weather/<island><0..2> = now / +2 h / +4 h game time), each an island outline
    // (d_/n_ ibiza|hawaii) with a weather icon (d_/n_ clear|cloudy|rainy|stormy) [DATA: frame labels]. The cycle's
    // forecast is not available outside FREERIDE and is random anyway, so the icon is the clear sky of that hour's
    // day / night [INF].
    if ( !bMediaWeather ) {
        return;
    }
    const int32_t key = static_cast<int32_t>( WeatherCycle::RetailBlock() & 0x7fffffff );
    static int32_t settle = 0;
    if ( key == mediaWeatherKey && settle > 0 ) {
        settle--; // the movie re-places its tiles for a few frames after the channel opens: re-apply
        if ( settle == 0 ) {
            return;
        }
    } else if ( key != mediaWeatherKey ) {
        settle = 30;
    } else {
        return;
    }
    mediaWeatherKey = key;
    for ( const char *pIsland : { "ibiza", "hawaii" } ) {
        for ( int32_t step = 0; step < 3; step++ ) {
            // The schedule the freeride weather follows (WeatherCycle::ScheduledIntempery): +2 h game time = 6 blocks.
            const double ahead = step * 2.0 * 3600.0;
            const int32_t at = WeatherCycle::RetailHour( ahead );
            const bool bDay = at >= 7 && at < 20;
            const int32_t state = WeatherCycle::ScheduledIntempery( pIsland[0] == 'h' ? 1 : 0, WeatherCycle::RetailBlock( ahead ) );
            const char *pIcon = state == 6 ? "stormy" : ( state == 3 || state == 5 ) ? "rainy" : ( state == 1 ? "clear" : "cloudy" );
            const std::string base = std::string( "/weather/" ) + pIsland + std::to_string( step );
            const char *pPrefix = bDay ? "d_" : "n_";
            const bool bIsland = mediaPlayer.gotoLabel( base + "/island", std::string( pPrefix ) + pIsland, false );
            const bool bIcon = mediaPlayer.gotoLabel( base + "/island/weather", std::string( pPrefix ) + pIcon, false );
            if ( CmdLine::HasArg( "-logmedia" ) ) {
                OTDU_LOG_INFO( "InteriorWalk: TDU Media weather %s -> %d %d\n", base.c_str(), bIsland ? 1 : 0, bIcon ? 1 : 0 );
            }
        }
    }
}

void InteriorWalk::buildNews( const std::string &tab ) {
    // The retail feed is the server's (news_<tab>); offline each tab lists what this profile owns / did [INF].
    newsItems.clear();
    const PlayerProfile &profile = GetPlayerProfile();
    auto add = [this]( const std::string &title, const std::string &date, const std::string &text ) {
        NewsItem item;
        item.Title = title;
        item.Date = date;
        item.Text = text;
        newsItems.push_back( std::move( item ) );
    };
    if ( tab.compare( 0, 4, "dlc_" ) == 0 ) {
        // TDU Shopping: the catalogue of the downloadable content the data carries (cars _isdlc, clothes _dlc). The Eden
        // store is gone, so Buy answers with the retail "unavailable" text [INF].
        XmbValue root = gpDatabase->getDocument().getRoot();
        if ( tab == "dlc_vehicles" ) {
            for ( uint32_t i = 0; i < root.getArraySize( "DBCarPhysicsData" ); i++ ) {
                XmbValue car = root.getArrayElement( "DBCarPhysicsData", i );
                if ( car["_isdlc"].asInt() != 0 && car["_isvalidpc"].asInt() != 0 ) {
                    const bool bOwned = std::find( profile.OwnedCars.begin(), profile.OwnedCars.end(), static_cast<int32_t>( car["_id_car"].asInt() ) ) != profile.OwnedCars.end();
                    add( FindCarDisplayName( static_cast<int32_t>( car["_id_car"].asInt() ) ), bOwned ? "Owned" : "Download", "Downloadable vehicle. The store is offline." );
                }
            }
        } else if ( tab == "dlc_avatar" ) {
            for ( uint32_t i = 0; i < root.getArraySize( "DBClothe" ); i++ ) {
                XmbValue row = root.getArrayElement( "DBClothe", i );
                if ( row["_dlc"].asInt() != 0 && row["_isvalid"].asBool() ) {
                    const int32_t id = static_cast<int32_t>( row["_id_num"].asInt() );
                    if ( const ClotheItem *pItem = FindClothe( id ) ) {
                        const bool bOwned = std::find( profile.OwnedClothes.begin(), profile.OwnedClothes.end(), id ) != profile.OwnedClothes.end();
                        add( pItem->Brand.empty() ? pItem->Name : pItem->Name + " - " + pItem->Brand, bOwned ? "Owned" : "Download", "Downloadable clothing. The store is offline." );
                    }
                }
            }
        }
    } else if ( tab == "news_game_progress" ) {
        int32_t level = 0;
        for ( int32_t skill = 0; skill < 4; skill++ ) {
            const std::vector<SkillLevel> &levels = GetSkillLevels( skill );
            const int32_t at = Max( 0, FindSkillLevelIndex( levels, profile.Points[skill] ) );
            level += at < static_cast<int32_t>( levels.size() ) ? levels[static_cast<size_t>( at )].Level : 0;
        }
        add( "Your level: " + std::to_string( level ), "Today", "Your global level is the sum of your four skill levels (Racing, Cruising, Collection, Social)." );
        add( "Money: $ " + std::to_string( profile.Money ), "Today", "The money in your wallet." );
        add( std::to_string( profile.OwnedCars.size() ) + " car(s) in your garages", "Today", "Visit a dealer to add to your collection." );
        add( std::to_string( profile.OwnedHouses.size() ) + " house(s) owned", "Today", "Change the furniture of a house from its Diary (MyTDUHouse)." );
        add( std::to_string( profile.EventsDone.size() ) + " event(s) completed", "Today", "Races, licence tests and challenges you finished." );
    } else if ( tab == "news_vehicles" ) {
        for ( const int32_t carId : profile.OwnedCars ) {
            add( FindCarDisplayName( carId ), "Garage", "This vehicle is in one of your garages." );
        }
    } else if ( tab == "news_avatar" ) {
        for ( const int32_t id : profile.OwnedClothes ) {
            if ( const ClotheItem *pItem = FindClothe( id ) ) {
                add( pItem->Name, pItem->Brand.empty() ? std::string( "Wardrobe" ) : pItem->Brand, "Wear it from the walk-in closet of a house." );
            }
        }
    } else if ( tab == "news_stickers" ) {
        for ( const std::string &bank : profile.OwnedStickerBanks ) {
            add( bank, "Collection", "A sticker pack you bought." );
        }
    }
    newsCursor = 0;
    newsTop = 0;
    newsSettle = 30;
}

void InteriorWalk::updateMediaNews( bool bForce ) {
    if ( !bMediaNews ) {
        return;
    }
    const std::string root = std::string( "/lists/news_list" );
    const std::string tab = mediaPlayer.getVariable( root + ":list_name" );
    if ( tab.empty() ) {
        return;
    }
    if ( tab != newsTab ) {
        newsTab = tab;
        buildNews( tab );
    }
    if ( !bForce && newsSettle <= 0 ) {
        return;
    }
    newsSettle--;
    const int32_t count = static_cast<int32_t>( newsItems.size() );
    mediaPlayer.setVariableBool( root + ":IsListEmpty", count == 0 );
    mediaPlayer.setVariableBool( "/lists:IsListEmpty", count == 0 );
    if ( count == 0 ) {
        mediaPlayer.setVariable( "/:NewsTitle", std::string() );
        mediaPlayer.setVariable( "/:NewsDescription", std::string() );
        mediaPlayer.setVariable( "/:CurrentNewsIndex", std::string() );
        mediaPlayer.setVariable( "/:NbNews", std::string() );
    }
    mediaPlayer.setListSelection( root, newsCursor - newsTop );
    for ( int32_t i = 0; i < 6; i++ ) {
        const std::string line = root + "/line" + std::to_string( i + 1 );
        const int32_t index = newsTop + i;
        if ( index < count ) {
            const NewsItem &item = newsItems[static_cast<size_t>( index )];
            mediaPlayer.setVariable( line + "/:news_title", item.Title ); // the text fields read ../../../:news_title: the line clip [DATA, probed]
            mediaPlayer.setVariable( line + "/:news_date", item.Date );
            mediaPlayer.setVariable( line + "/content/:news_date", item.Date );
            mediaPlayer.gotoLabel( line + "/content/checkbox", item.bTicked ? "on" : "default", false );
            mediaPlayer.invoke( root, "SetLineState", { std::to_string( i + 1 ), "normal" } );
        } else {
            mediaPlayer.invoke( root, "SetLineState", { std::to_string( i + 1 ), "empty" } );
        }
    }
    if ( count > 0 ) {
        const NewsItem &item = newsItems[static_cast<size_t>( newsCursor )];
        mediaPlayer.setVariable( "/:NewsTitle", item.Title );
        mediaPlayer.setVariable( "/:NewsDescription", item.Text );
        mediaPlayer.setVariable( "/:CurrentNewsIndex", std::to_string( newsCursor + 1 ) );
        mediaPlayer.setVariable( "/:NbNews", std::to_string( count ) );
    }
}

void InteriorWalk::probeDlc() {
    if ( gpDatabase == nullptr ) {
        return;
    }
    XmbValue root = gpDatabase->getDocument().getRoot();
    for ( const char *pTable : { "DBFurniture", "DBClothe", "DBCarPhysicsData", "DBStickersBanks", "DBCarShop", "DBHouse", "DBMaterial" } ) {
        const uint32_t count = root.getArraySize( pTable );
        uint32_t dlc = 0, field = 0;
        std::string sample;
        for ( uint32_t i = 0; i < count; i++ ) {
            XmbValue row = root.getArrayElement( pTable, i );
            for ( const char *pField : { "_isdlc", "_dlc", "_isDLC", "_dlcid", "_dlc_id" } ) {
                if ( row[pField].asInt() != 0 ) {
                    dlc++;
                    field = 1;
                    if ( sample.empty() ) {
                        sample = std::string( pField ) + " row " + std::to_string( i );
                    }
                    break;
                }
            }
        }
        OTDU_LOG_INFO( "InteriorWalk: DLC probe %s: %u rows, %u flagged (%s)\n", pTable, count, dlc, sample.c_str() );
        (void)field;
    }
}

void InteriorWalk::closeMedia() {
    bMediaOpen = false;
    bMediaWeather = false;
    bMediaNews = false;
    bMediaDlc = false;
    updateMusic(); // the room's track comes back
    mediaPlayer.unload();
    walk.resume( scene );
    OTDU_LOG_INFO( "InteriorWalk: TDU Media closed\n" );
}

void InteriorWalk::routeMediaInput() {
    // The movie's key catchers: 13 validate, 8 back, 1 / 2 / 14 / 15 the arrows (the HOME routing) [DATA + INF].
    if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
        if ( bMediaDlc && !newsItems.empty() ) {
            // "Buy this DLC": the Eden store is gone - the retail "unavailable" answer instead of its purchase popup [INF].
            PlayFrontEndCue( "wrong" );
            const std::string text = mediaPlayer.getVariable( "/:m_DlcUnavailable_" ); // the movie's own localized string
            mediaToast = text.empty() ? std::string( "This downloadable content is unavailable." ) : text;
            mediaToastTimer = 3.0f;
        } else {
            mediaPlayer.sendKey( 13 );
        }
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
        if ( !mediaPlayer.sendKey( 8 ) ) {
            closeMedia();
            return;
        }
    }
    const bool bUp = gpInput->wasPressed( eInputAction::IA_MenuUp );
    const bool bDown = gpInput->wasPressed( eInputAction::IA_MenuDown );
    if ( bMediaNews && !newsItems.empty() && ( bUp || bDown ) ) {
        // The native list engine's cursor is the game's here: move it, scroll the 6-line view, refill.
        const int32_t count = static_cast<int32_t>( newsItems.size() );
        newsCursor = Clamp( newsCursor + ( bDown ? 1 : -1 ), 0, count - 1 );
        if ( newsCursor < newsTop ) {
            newsTop = newsCursor;
        } else if ( newsCursor >= newsTop + 6 ) {
            newsTop = newsCursor - 5;
        }
        newsSettle = 20;
        updateMediaNews( true );
    } else {
        if ( bUp ) {
            mediaPlayer.sendKey( 14 );
        }
        if ( bDown ) {
            mediaPlayer.sendKey( 15 );
        }
    }
    if ( bMediaNews && gpInput->wasPressed( eInputAction::IA_MenuOption1 ) ) {
        // Y = "Delete selected News" (the movie's own button sends tdmd:news:<tab>:delt; its key is not decoded): the
        // ticked rows go for this session [INF].
        newsItems.erase( std::remove_if( newsItems.begin(), newsItems.end(), []( const NewsItem &item ) { return item.bTicked; } ), newsItems.end() );
        newsCursor = Clamp( newsCursor, 0, Max( 0, static_cast<int32_t>( newsItems.size() ) - 1 ) );
        newsTop = Clamp( newsTop, 0, Max( 0, static_cast<int32_t>( newsItems.size() ) - 6 ) );
        updateMediaNews( true );
    }
    for ( const int32_t side : { 1, 2 } ) {
        const eInputAction action = side == 1 ? eInputAction::IA_MenuLeft : eInputAction::IA_MenuRight;
        if ( gpInput->wasPressed( action ) ) {
            // In the news list the arrows switch the category tabs (the tabs clip owns them).
            if ( !( bMediaNews && mediaPlayer.invoke( "/lists", "changeTab", { side == 1 ? "left" : "right" } ) ) ) {
                mediaPlayer.sendKey( static_cast<uint8_t>( side ) );
            }
        }
    }
}

void InteriorWalk::updateClosetItem() {
    // The strip's labels: /:ItemName (read by the closet root) and the brand
    // logo frame /:logo_Brand [DATA: the names; the logo frame names are not
    // decoded, left empty].
    FlashPlayer &ui = scene.getUi();
    const ClotheItem *pItem = closetIndex >= 0 && closetIndex < static_cast<int32_t>( closetItems.size() )
                                  ? FindClothe( closetItems[static_cast<size_t>( closetIndex )] )
                                  : nullptr;
    ui.setVariable( "/:ItemName", pItem != nullptr ? pItem->Name : std::string() );
    if ( bAvatarUi && pItem != nullptr ) {
        // The shop card's A reads Solded / DLC_Locked / IsEnoughMoney (SHOPSAVATAR item_selection A()) [DATA].
        const PlayerProfile &profile = GetPlayerProfile();
        const bool bOwned = std::find( profile.OwnedClothes.begin(), profile.OwnedClothes.end(), pItem->Id ) != profile.OwnedClothes.end();
        ui.setVariableBool( "/:Solded", bOwned );
        ui.setVariableBool( "/:DLC_Locked", false );
        ui.setVariableBool( "/:IsEnoughMoney", profile.Money >= pItem->Price );
        ui.setVariable( "/:CurrentPrice", "$ " + std::to_string( pItem->Price ) );
    }
    ui.setVariable( "/:logo_Brand", pItem != nullptr ? ToLower( pItem->Brand ) : std::string() );
}

void InteriorWalk::openHomePage( const std::string &type ) {
    // The FpSelectable types of the house banks (houses_spec.md 5) -> the
    // HOME.vmf pages [DATA: the root labels dressing_in, diary_in, garage_*].
    const char *pLabel = type == "dressing" ? "dressing_in" : ( type == "diary" ? "diary_in" : "garage_in" );
    homePage = type;
    walk.clearSelection( scene );
    scene.getUi().gotoLabel( "/", pLabel, true );
    OTDU_LOG_INFO( "InteriorWalk: HOME page '%s' (%s)\n", type.c_str(), pLabel );
}

void InteriorWalk::routeHomeInput() {
    updateAlbum( false );
    if ( bAlbumOpen && !albumFiles.empty() ) {
        // Y deletes the focused / zoomed photo (a second press confirms; the file moves to photos/deleted/).
        const int32_t target = albumZoom >= 0 ? albumZoom : albumFocus;
        if ( gpInput->wasPressed( eInputAction::IA_MenuOption1 ) && target >= 0 && target < static_cast<int32_t>( albumFiles.size() ) ) {
            if ( !bAlbumDeleteArmed ) {
                bAlbumDeleteArmed = true;
                showMessage( "Press Y again to delete this photo (it moves to photos/deleted)" );
            } else {
                bAlbumDeleteArmed = false;
                const std::filesystem::path file( albumFiles[static_cast<size_t>( target )] );
                std::error_code error;
                std::filesystem::create_directories( file.parent_path() / "deleted", error );
                std::filesystem::rename( file, file.parent_path() / "deleted" / file.filename(), error );
                OTDU_LOG_INFO( "InteriorWalk: My Photos: deleted '%s' (%s)\n", file.string().c_str(), error ? error.message().c_str() : "ok" );
                albumFiles.erase( albumFiles.begin() + target );
                albumZoom = -1;
                albumFocus = -1;
                updateAlbum( true );
            }
            return;
        }
    }
    if ( albumZoom >= 0 ) {
        // The zoomed photo: Left / Right browse, A / B close; the movie's page waits.
        const int32_t count = static_cast<int32_t>( albumFiles.size() );
        if ( gpInput->wasPressed( eInputAction::IA_MenuLeft ) && count > 0 ) {
            albumZoom = ( albumZoom + count - 1 ) % count;
        } else if ( gpInput->wasPressed( eInputAction::IA_MenuRight ) && count > 0 ) {
            albumZoom = ( albumZoom + 1 ) % count;
        } else if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) || gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
            albumZoom = -1;
        }
        return;
    }
    // Pad / keyboard -> HOME.vmf, the SHOPSCAR routing (gm_shop.cpp
    // routeInput): the buttons' key conditions (13 validate, 14 / 15 up /
    // down, 1 / 2 left / right), B() of the focus clip /:Clip [DATA + INF].
    FlashPlayer &ui = scene.getUi();
    if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
        if ( !ui.sendKey( 13 ) ) {
            ui.invokeMethod( "/:Clip", "A", {} );
        }
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
        ui.invokeMethod( "/:Clip", "B", {} );
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuUp ) ) {
        ui.sendKey( 14 );
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuDown ) ) {
        ui.sendKey( 15 );
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuLeft ) ) {
        ui.sendKey( 1 );
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuRight ) ) {
        ui.sendKey( 2 );
    }
    if ( ( bStickUi || bAvatarUi || bTuneUi ) && gpInput->wasMouseClicked() ) {
        ui.sendMouseRelease( gpInput->getMouseX(), gpInput->getMouseY() );
    }
    if ( bStickUi ) {
        // The shoulder buttons / X / Y / the history button of the sticker
        // pages (the movie's buttons: key 49 / 51 the previous / next tool or
        // pack, 120 / 121 X / Y, 6 the history) [DATA: the strip's key
        // conditions]; the port's pad map is the pause menu's (L1 / R1 are Q /
        // E on the keyboard).
        if ( gpInput->wasPressed( eInputAction::IA_CarBackView ) || gpInput->wasKeyPressed( SDL_SCANCODE_Q ) ) {
            ui.sendKey( 49 );
        }
        if ( gpInput->wasPressed( eInputAction::IA_CarCamera ) || gpInput->wasKeyPressed( SDL_SCANCODE_E ) ) {
            ui.sendKey( 51 );
        }
        if ( gpInput->wasPressed( eInputAction::IA_MenuOption1 ) ) {
            ui.sendKey( 120 );
        }
        if ( gpInput->wasPressed( eInputAction::IA_MenuOption2 ) ) {
            ui.sendKey( 121 );
        }
        if ( gpInput->wasPressed( eInputAction::IA_Map ) || gpInput->wasKeyPressed( SDL_SCANCODE_H ) ||
             gpInput->wasKeyPressed( SDL_SCANCODE_DELETE ) ) {
            ui.sendKey( 6 );
        }
    }
}

void InteriorWalk::addFurnitureSelectables() {
    // Each Entity__MyHouseObject model a box selectable over its bounds (the
    // shop cars' law, gm_shop.cpp), "furniture" for the walk, live only in
    // the MyTDUHouse mode [INF: the retail furniture pick is ENC].
    furnitureSelectables.clear();
    for ( const IntroCinematic::FurnitureSlotInfo &slot : scene.getFurnitureSlots() ) {
        const Vector3f size = slot.BoundsMax - slot.BoundsMin;
        if ( size.x <= 0.0f || size.y <= 0.0f || size.z <= 0.0f ) {
            continue;
        }
        const Vector3f center = ( slot.BoundsMin + slot.BoundsMax ) * 0.5f;
        const Matrix4x4f toUnit = Matrix4x4f::Scale( Vector3f( 1.0f / size.x, 1.0f / size.y, 1.0f / size.z ) ) *
                                  Matrix4x4f::Translation( center * -1.0f ) * slot.ModelToScene.inverse();
        IntroCinematic::Volume volume;
        volume.Name = slot.Slot;
        volume.OfType = 2;
        volume.SelectableType = 57;
        volume.SelectableString = "furniture";
        for ( int32_t r = 0; r < 4; r++ ) {
            for ( int32_t c = 0; c < 4; c++ ) {
                volume.Matrix[r][c] = toUnit.m[r][c];
            }
        }
        volume.Center = slot.ModelToScene.transformPoint( center );
        const int32_t index = scene.addSelectable( volume );
        if ( index >= 0 ) {
            furnitureSelectables[index] = slot.Slot;
        }
    }
    // The furniture is selectable in MyTDUHouse only, the room's own
    // selectables outside it.
    walk.setSelectableFilter( [this]( int32_t index ) {
        const bool bFurniture = furnitureSelectables.count( index ) != 0;
        return myHouseMode ? bFurniture : !bFurniture;
    } );
    OTDU_LOG_INFO( "InteriorWalk: %zu furniture selectable(s)\n", furnitureSelectables.size() );
}

const char *InteriorWalk::SurfacePrefix( int32_t type ) {
    // The room materials a finish replaces: lph_l3di's Mat_Floor1_09 /
    // Mat_Wall1_38 (pool_interior_spec.md 13: MAT_FLOOR1_, MAT_WALL1_) [DATA].
    return type == 1 ? "mat_floor" : "mat_wall";
}

const char *InteriorWalk::SurfaceKey( int32_t type ) { return type == 1 ? "#floor" : "#wall"; }

void InteriorWalk::startSurfaceEdit( int32_t type ) {
    furnitureEdit = FurnitureEdit();
    for ( const RoomMaterialItem *pItem : FindRoomMaterialsOfType( type ) ) {
        furnitureEdit.Banks.push_back( pItem->Bank );
    }
    if ( furnitureEdit.Banks.empty() ) {
        return;
    }
    // The current finish: the saved choice, else the authored one ("").
    const auto &choices = GetPlayerProfile().FurnitureChoices;
    auto it = choices.find( houseSpot + ":" + SurfaceKey( type ) );
    furnitureEdit.OriginalBank = it != choices.end() ? it->second : std::string();
    furnitureEdit.Banks.insert( furnitureEdit.Banks.begin(), std::string() ); // 1: the house's own
    furnitureEdit.Index = 0;
    for ( size_t i = 0; i < furnitureEdit.Banks.size(); i++ ) {
        if ( furnitureEdit.Banks[i] == furnitureEdit.OriginalBank ) {
            furnitureEdit.Index = static_cast<int32_t>( i );
        }
    }
    furnitureEdit.bActive = true;
    furnitureEdit.SurfaceType = type;
    walk.clearSelection( scene );
    OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse: editing the %s ('%s'), %zu finish(es)\n", type == 1 ? "floor" : "walls",
                   furnitureEdit.OriginalBank.c_str(), furnitureEdit.Banks.size() - 1 );
    showFurnitureChoice();
}

void InteriorWalk::startFurnitureEdit( int32_t selectable ) {
    auto it = furnitureSelectables.find( selectable );
    if ( it == furnitureSelectables.end() ) {
        return;
    }
    const std::vector<IntroCinematic::FurnitureSlotInfo> slots = scene.getFurnitureSlots();
    const IntroCinematic::FurnitureSlotInfo *pSlot = nullptr;
    for ( const IntroCinematic::FurnitureSlotInfo &slot : slots ) {
        if ( slot.Slot == it->second ) {
            pSlot = &slot;
        }
    }
    if ( pSlot == nullptr ) {
        return;
    }
    furnitureEdit = FurnitureEdit();
    // The slot's choices: the DBFurniture rows of _type = slot Type + 1 [DATA:
    // ChaiSalD 1 <-> chaisal* 2, sofaL 8 <-> sofal_* 9, TabRecE 11 <-> tabrec* 12].
    for ( const FurnitureItem *pItem : FindFurnitureOfType( pSlot->Type + 1 ) ) {
        furnitureEdit.Banks.push_back( pItem->Bank );
    }
    if ( std::find( furnitureEdit.Banks.begin(), furnitureEdit.Banks.end(), pSlot->Bank ) == furnitureEdit.Banks.end() ) {
        furnitureEdit.Banks.insert( furnitureEdit.Banks.begin(), pSlot->Bank );
    }
    // A Group > 0 is a set (the six dining chairs: group 2, the bar stools:
    // group 3 [DATA]) that changes together [INF: the retail set rule is ENC].
    for ( const IntroCinematic::FurnitureSlotInfo &slot : slots ) {
        const bool bSame = slot.Slot == pSlot->Slot ||
                           ( pSlot->Group > 0 && slot.Group == pSlot->Group && slot.Type == pSlot->Type );
        if ( bSame ) {
            furnitureEdit.Slots.push_back( slot.Slot );
            furnitureEdit.Originals.push_back( { slot.Bank, slot.Color } );
        }
    }
    furnitureEdit.bActive = true;
    furnitureEdit.OriginalBank = pSlot->Bank;
    furnitureEdit.OriginalColor = pSlot->Color;
    furnitureEdit.Color = pSlot->Color;
    furnitureEdit.NumColors = pSlot->NumColors;
    for ( size_t i = 0; i < furnitureEdit.Banks.size(); i++ ) {
        if ( furnitureEdit.Banks[i] == pSlot->Bank ) {
            furnitureEdit.Index = static_cast<int32_t>( i );
        }
    }
    walk.clearSelection( scene );
    OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse: editing '%s' (type %d, group %d, %s colour %d/%d), %zu model(s), %zu slot(s)\n",
                   pSlot->Slot.c_str(), pSlot->Type, pSlot->Group, pSlot->Bank.c_str(), pSlot->Color + 1, pSlot->NumColors,
                   furnitureEdit.Banks.size(), furnitureEdit.Slots.size() );
    showFurnitureChoice();
}

void InteriorWalk::showFurnitureChoice() {
    const std::string &bank = furnitureEdit.Banks[static_cast<size_t>( furnitureEdit.Index )];
    if ( furnitureEdit.SurfaceType != 0 ) {
        const RoomMaterialItem *pFinish = FindRoomMaterialByBank( bank );
        const bool bSame = bank == furnitureEdit.OriginalBank;
        std::string text = std::string( furnitureEdit.SurfaceType == 1 ? "Floor: " : "Walls: " ) +
                           ( bank.empty() ? std::string( "the house's own" ) : ( pFinish != nullptr ? pFinish->Name : bank ) ) +
                           "  (" + std::to_string( furnitureEdit.Index + 1 ) + "/" +
                           std::to_string( furnitureEdit.Banks.size() ) + ")";
        text += bSame ? "  - yours" : "  - $" + std::to_string( pFinish != nullptr ? pFinish->Price : 0 );
        text += "\nLeft / Right: change   A: " + std::string( bSame ? "keep" : "buy" ) + "   B: cancel";
        showMessage( text );
        return;
    }
    const FurnitureItem *pItem = FindFurnitureByBank( bank );
    const bool bSameModel = bank == furnitureEdit.OriginalBank;
    const int32_t pieces = static_cast<int32_t>( furnitureEdit.Slots.size() );
    std::string text = ( pItem != nullptr ? pItem->Name : bank ) + "  (" + std::to_string( furnitureEdit.Index + 1 ) + "/" +
                       std::to_string( furnitureEdit.Banks.size() ) + ")";
    if ( pieces > 1 ) {
        text += "  x" + std::to_string( pieces );
    }
    text += bSameModel ? "  - yours" : "  - $" + std::to_string( ( pItem != nullptr ? pItem->Price : 0 ) * pieces );
    if ( furnitureEdit.NumColors > 1 ) {
        text += "\nColour " + std::to_string( furnitureEdit.Color + 1 ) + "/" + std::to_string( furnitureEdit.NumColors );
    }
    text += "\nLeft / Right: model   Up / Down: colour   A: " +
            std::string( !bSameModel ? "buy" : ( furnitureEdit.Color != furnitureEdit.OriginalColor ? "apply" : "keep" ) ) +
            "   B: cancel";
    showMessage( text );
}

void InteriorWalk::tickSurfaceEdit() {
    const int32_t count = static_cast<int32_t>( furnitureEdit.Banks.size() );
    const char *pPrefix = SurfacePrefix( furnitureEdit.SurfaceType );
    int32_t step = 0;
    if ( gpInput->wasPressed( eInputAction::IA_MenuRight ) ) {
        step = 1;
    } else if ( gpInput->wasPressed( eInputAction::IA_MenuLeft ) ) {
        step = count - 1;
    }
    if ( step != 0 ) {
        for ( int32_t tries = 0; tries < count; tries++ ) {
            furnitureEdit.Index = ( furnitureEdit.Index + step ) % count;
            if ( scene.applyRoomMaterial( pPrefix, furnitureEdit.Banks[static_cast<size_t>( furnitureEdit.Index )] ) >= 0 ) {
                break;
            }
        }
        showFurnitureChoice();
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
        scene.applyRoomMaterial( pPrefix, furnitureEdit.OriginalBank );
        furnitureEdit = FurnitureEdit();
        scene.closeTutorial();
        return;
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
        const std::string bank = furnitureEdit.Banks[static_cast<size_t>( furnitureEdit.Index )];
        if ( bank != furnitureEdit.OriginalBank ) {
            // The row's _price [INF: the retail prices / _level gate are ENC];
            // back to the house's own finish is free.
            const RoomMaterialItem *pFinish = FindRoomMaterialByBank( bank );
            const int32_t price = pFinish != nullptr ? pFinish->Price : 0;
            PlayerProfile &profile = GetPlayerProfile();
            if ( profile.Money < price ) {
                showMessage( "Not enough money ($" + std::to_string( price ) + ")." );
                return;
            }
            profile.Money -= price;
            profile.FurnitureChoices[houseSpot + ":" + SurfaceKey( furnitureEdit.SurfaceType )] = bank;
            SaveProfile( "MyTDUHouse walls / floor" );
            OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse: %s -> '%s' for $%d (money %d)\n",
                           furnitureEdit.SurfaceType == 1 ? "floor" : "walls", bank.c_str(), price, profile.Money );
            showMessage( bank.empty() ? std::string( "Back to the house's own." )
                                      : ( pFinish != nullptr ? pFinish->Name : bank ) + " bought." );
        } else {
            scene.closeTutorial();
        }
        furnitureEdit = FurnitureEdit();
    }
}

void InteriorWalk::tickFurnitureEdit() {
    if ( furnitureEdit.SurfaceType != 0 ) {
        tickSurfaceEdit();
        return;
    }
    const int32_t count = static_cast<int32_t>( furnitureEdit.Banks.size() );
    int32_t step = 0;
    if ( gpInput->wasPressed( eInputAction::IA_MenuRight ) ) {
        step = 1;
    } else if ( gpInput->wasPressed( eInputAction::IA_MenuLeft ) ) {
        step = count - 1;
    }
    if ( step != 0 ) {
        // A bank that does not load is skipped (a DBFurniture row may name a
        // model the folder does not ship).
        for ( int32_t tries = 0; tries < count; tries++ ) {
            furnitureEdit.Index = ( furnitureEdit.Index + step ) % count;
            const std::string &bank = furnitureEdit.Banks[static_cast<size_t>( furnitureEdit.Index )];
            bool bLoaded = true;
            for ( const std::string &slot : furnitureEdit.Slots ) {
                bLoaded = scene.replaceFurniture( slot, bank ) && bLoaded;
            }
            if ( bLoaded ) {
                break;
            }
        }
        // The new model's colour count (the colour stays when it has it).
        for ( const IntroCinematic::FurnitureSlotInfo &slot : scene.getFurnitureSlots() ) {
            if ( slot.Slot == furnitureEdit.Slots.front() ) {
                furnitureEdit.NumColors = slot.NumColors;
                furnitureEdit.Color = slot.Color;
            }
        }
        showFurnitureChoice();
    }
    if ( furnitureEdit.NumColors > 1 &&
         ( gpInput->wasPressed( eInputAction::IA_MenuUp ) || gpInput->wasPressed( eInputAction::IA_MenuDown ) ) ) {
        const int32_t colors = furnitureEdit.NumColors;
        furnitureEdit.Color =
            ( furnitureEdit.Color + ( gpInput->wasPressed( eInputAction::IA_MenuDown ) ? 1 : colors - 1 ) ) % colors;
        for ( const std::string &slot : furnitureEdit.Slots ) {
            scene.setFurnitureColor( slot, furnitureEdit.Color );
        }
        OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse: colour %d/%d\n", furnitureEdit.Color + 1, colors );
        showFurnitureChoice();
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuBack ) ) {
        for ( size_t i = 0; i < furnitureEdit.Slots.size(); i++ ) {
            scene.replaceFurniture( furnitureEdit.Slots[i], furnitureEdit.Originals[i].first );
            scene.setFurnitureColor( furnitureEdit.Slots[i], furnitureEdit.Originals[i].second );
        }
        furnitureEdit = FurnitureEdit();
        scene.closeTutorial();
        return;
    }
    if ( gpInput->wasPressed( eInputAction::IA_MenuValidate ) ) {
        const std::string &bank = furnitureEdit.Banks[static_cast<size_t>( furnitureEdit.Index )];
        const bool bNewModel = bank != furnitureEdit.OriginalBank;
        const bool bNewColor = furnitureEdit.Color != furnitureEdit.OriginalColor;
        PlayerProfile &profile = GetPlayerProfile();
        const FurnitureItem *pItem = FindFurnitureByBank( bank );
        if ( bNewModel || bNewColor ) {
            // A new model costs its row's _price per piece; a colour of a
            // model you have is free [INF: the retail MyTDUHouse prices and
            // the _level gate are ENC].
            const int32_t price = bNewModel ? ( pItem != nullptr ? pItem->Price : 0 ) *
                                                  static_cast<int32_t>( furnitureEdit.Slots.size() )
                                            : 0;
            if ( profile.Money < price ) {
                showMessage( "Not enough money ($" + std::to_string( price ) + ")." );
                return;
            }
            profile.Money -= price;
            for ( const std::string &slot : furnitureEdit.Slots ) {
                profile.FurnitureChoices[houseSpot + ":" + slot] = bank + "#" + std::to_string( furnitureEdit.Color );
            }
            {
                // Furniture bought: the distinct models placed (COLLECTION_FURNITURES_5 / 10 / 20 / 35 [DATA],
                // INF: the count is the distinct furniture banks, walls / floors excluded).
                std::set<std::string> models;
                for ( const auto &choice : profile.FurnitureChoices ) {
                    const size_t hash = choice.second.find( '#' );
                    if ( hash != std::string::npos ) {
                        models.insert( choice.second.substr( 0, hash ) );
                    }
                }
                AwardCollectionMilestones( "COLLECTION_FURNITURES", static_cast<int32_t>( models.size() ) );
            }
            SaveProfile( "MyTDUHouse furniture" );
            OTDU_LOG_INFO( "InteriorWalk: MyTDUHouse: %zu slot(s) -> %s colour %d for $%d (money %d)\n",
                           furnitureEdit.Slots.size(), bank.c_str(), furnitureEdit.Color + 1, price, profile.Money );
            showMessage( ( pItem != nullptr ? pItem->Name : bank ) + ( bNewModel ? " bought." : ": new colour." ) );
        } else {
            scene.closeTutorial();
        }
        furnitureEdit = FurnitureEdit();
    }
}
