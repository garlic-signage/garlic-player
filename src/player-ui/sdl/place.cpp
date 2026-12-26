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
#include "place.hpp"

#include <algorithm>
#include <cmath>

namespace player
{
    SDL_FRect place(const SDL_FRect &area, float width, float height, const std::string &fit,
                    const std::string &media_align)
    {
        float w = width;
        float h = height;
        if (width > 0 && height > 0)
        {
            float meet  = std::min(area.w / width, area.h / height);
            float cover = std::max(area.w / width, area.h / height);
            if (fit == "fill")
            {
                w = area.w;
                h = area.h;
            }
            else if (fit == "meet" || (fit == "meetbest" && (width > area.w || height > area.h)))
            {
                w = width * meet;
                h = height * meet;
            }
            else if (fit == "slice")
            {
                w = width * cover;
                h = height * cover;
            }
        }

        // mediaAlign: topLeft, topMid, topRight, midLeft, center, midRight, bottomLeft, bottomMid, bottomRight
        float fx = 0;
        float fy = 0;
        if (media_align == "center")
            fx = fy = 0.5F;
        else if (media_align == "topmid")
            fx = 0.5F;
        else if (media_align == "topright")
            fx = 1;
        else if (media_align == "midleft")
            fy = 0.5F;
        else if (media_align == "midright")
        {
            fx = 1;
            fy = 0.5F;
        }
        else if (media_align == "bottomleft")
            fy = 1;
        else if (media_align == "bottommid")
        {
            fx = 0.5F;
            fy = 1;
        }
        else if (media_align == "bottomright")
            fx = fy = 1;
        return {area.x + (area.w - w) * fx, area.y + (area.h - h) * fy, w, h};
    }

    std::vector<WipeBand> wipeBands(const SDL_Rect &area, const std::string &wipe, float edge, float share, bool out)
    {
        constexpr int max_bands = 64;

        std::vector<WipeBand> bands;
        bool across  = wipe == "leftToRight" || wipe == "rightToLeft";
        bool reverse = wipe == "rightToLeft" || wipe == "bottomToTop";
        int  length  = across ? area.w : area.h;
        auto add     = [&](int from, int to, float opacity) // on the way of the edge
        {
            if (to <= from || opacity <= 0)
                return;
            WipeBand band{area, opacity};
            (across ? band.area.x : band.area.y) += reverse ? length - to : from;
            (across ? band.area.w : band.area.h) = to - from;
            bands.push_back(band);
        };
        float soft  = std::max(edge, 0.0F) * static_cast<float>(length);
        float front = std::clamp(share, 0.0F, 1.0F) * (static_cast<float>(length) + soft);
        int   first = std::clamp(static_cast<int>(std::lround(front - soft)), 0, length); // of the soft edge
        int   last  = std::clamp(static_cast<int>(std::lround(front)), 0, length);

        if (!out)
            add(0, first, 1);
        int count = std::min(last - first, max_bands);
        for (int i = 0; i < count; ++i)
        {
            int   from    = first + (last - first) * i / count;
            int   to      = first + (last - first) * (i + 1) / count;
            float reached = std::clamp((front - static_cast<float>(from + to) / 2) / std::max(soft, 1.0F), 0.0F, 1.0F);
            add(from, to, out ? 1 - reached : reached);
        }
        if (out)
            add(last, length, 1);
        return bands;
    }
}
