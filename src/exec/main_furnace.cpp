#include "exception.hpp"
#include "log.hpp"
#include "racecar/furnace.hpp"

#include <SDL3/SDL_main.h>

#include <cstdlib>
#include <filesystem>

/// Ideally we pass this in as a flag when running the program.
static constexpr bool USE_FULLSCREEN = true;

int main( int, char*[] )
{
    try {
        std::filesystem::current_path( RACECAR_WORKING_DIR );
        racecar::furnace( USE_FULLSCREEN );
    } catch ( const racecar::Exception& ex ) {
        racecar::log::error( "[RACECAR] {}", ex.what( ) );
        return EXIT_FAILURE;
    } catch ( const std::exception& ex ) {
        racecar::log::error( "[RACECAR] Caught standard exception: {}", ex.what( ) );
        return EXIT_FAILURE;
    } catch ( ... ) {
        racecar::log::error( "[RACECAR] Caught an unknown exception" );
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
