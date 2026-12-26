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
#include "wipe_mask.hpp"

#include <cmath>

namespace player
{
    namespace
    {
        bool prepare(SDL_Renderer &renderer, SDL_Texture *&texture, SDL_TextureAccess access, int width, int height)
        {
            if (texture != nullptr && texture->w == width && texture->h == height)
                return true;
            SDL_DestroyTexture(texture);
            texture = SDL_CreateTexture(&renderer, SDL_PIXELFORMAT_RGBA32, access, width, height);
            return texture != nullptr;
        }
    }

    WipeMask::~WipeMask()
    {
        SDL_DestroyTexture(picture);
        SDL_DestroyTexture(mask);
    }

    bool WipeMask::draw(SDL_Renderer &renderer, const SDL_Rect &area, const garlic::core::smil::WipeMap &map, float share,
                        float edge, bool out, const std::function<void()> &draw)
    {
        // what is there times the alpha of the mask
        const SDL_BlendMode times_alpha =
            SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
                                       SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
        if (area.w <= 0 || area.h <= 0 || !prepare(renderer, picture, SDL_TEXTUREACCESS_TARGET, area.w, area.h) ||
            !prepare(renderer, mask, SDL_TEXTUREACCESS_STREAMING, map.width, map.height) ||
            !SDL_SetTextureBlendMode(mask, times_alpha))
            return false;

        pixels.assign(map.time.size() * 4, 255);
        for (std::size_t i = 0; i < map.time.size(); ++i)
        {
            float fresh       = garlic::core::smil::wipeProgress(map.time[i], share, edge);
            pixels[i * 4 + 3] = static_cast<std::uint8_t>(std::lround((out ? 1 - fresh : fresh) * 255));
        }
        SDL_UpdateTexture(mask, nullptr, pixels.data(), map.width * 4);

        SDL_Texture *before = SDL_GetRenderTarget(&renderer);
        if (!SDL_SetRenderTarget(&renderer, picture))
            return false;
        SDL_SetRenderDrawColor(&renderer, 0, 0, 0, 0);
        SDL_RenderClear(&renderer);
        draw();
        bool masked = SDL_RenderTexture(&renderer, mask, nullptr, nullptr);
        SDL_SetRenderTarget(&renderer, before);
        if (!masked)
            return false;

        SDL_SetTextureBlendMode(picture, SDL_BLENDMODE_BLEND_PREMULTIPLIED); // drawn on transparent
        SDL_FRect where{static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.w),
                        static_cast<float>(area.h)};
        return SDL_RenderTexture(&renderer, picture, nullptr, &where);
    }
}
