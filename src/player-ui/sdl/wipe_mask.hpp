/*
 garlic-player: SMIL Player for Digital Signage
 Copyright (C) 2026 Nikolaos Sagiadinos <garlic@saghiadinos.de>
 This file is part of the GarlicSignage source code

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU Affero General Public License, version 3,
 as published by the Free Software Foundation.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Affero General Public License for more details.

 You should have received a copy of the GNU Affero General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
#ifndef PLAYER_UI_SDL_WIPE_MASK_HPP
#define PLAYER_UI_SDL_WIPE_MASK_HPP

#include "smil/wipe.hpp"

#include <SDL3/SDL_render.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace player
{
    /**
     * irisWipe, clockWipe, snakeWipe: draws something into a texture, takes away what the wipe hides of it and puts it
     * on the screen. The textures are kept for the next frame.
     */
    class WipeMask
    {
        public:
            WipeMask() = default;
            ~WipeMask();
            WipeMask(const WipeMask &)            = delete;
            WipeMask &operator=(const WipeMask &) = delete;

            /// area: the region. share: done of the way, 0 to 1. out: what the wipe has reached goes, else it comes.
            /// draw() draws with area at 0, 0. false if the renderer cannot do it.
            bool draw(SDL_Renderer &renderer, const SDL_Rect &area, const garlic::core::smil::WipeMap &map, float share,
                      float edge, bool out, const std::function<void()> &draw);

        private:
            SDL_Texture              *picture = nullptr; // in the size of the region
            SDL_Texture              *mask    = nullptr; // in the size of the map
            std::vector<std::uint8_t> pixels;
    };
}

#endif // PLAYER_UI_SDL_WIPE_MASK_HPP
