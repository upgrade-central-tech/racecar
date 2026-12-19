#pragma once

#include "gpu/common.hpp"

#include <SDL3/SDL.h>

namespace racecar {

struct Context {
    SDL_Window* window = nullptr;
};

} // namespace racecar
