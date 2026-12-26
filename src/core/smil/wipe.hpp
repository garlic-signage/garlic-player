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
#ifndef GARLIC_CORE_SMIL_WIPE_HPP
#define GARLIC_CORE_SMIL_WIPE_HPP

#include "smil/document.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace garlic::core::smil
{
    /// barWipe: one straight edge, the players draw it without a map.
    bool isBarWipe(std::string_view wipe);

    /**
     * How a wipe goes over a region (Media::trans_in_wipe): a small picture that says for every point when it changes
     * from the old to the new medium, 0 = at the beginning, 65535 = at the end. The players scale it to the region.
     * What a point shows when share (0 to 1) of the way is done: wipeProgress().
     */
    struct WipeMap
    {
        int                        width  = 0;
        int                        height = 0;
        std::vector<std::uint16_t> time; // rows from the top
    };

    /// irisWipe, clockWipe, snakeWipe; aspect: width / height of the region.
    WipeMap wipeMap(std::string_view wipe, double aspect);

    /// How much of the new medium a point of the map shows, 0 to 1. edge: the share of the way that a point needs.
    inline float wipeProgress(std::uint16_t time, float share, float edge)
    {
        float left = share * (1 + edge) - static_cast<float>(time) / 65535;
        if (edge <= 0)
            return left > 0 ? 1.0F : 0.0F;
        return left <= 0 ? 0.0F : left >= edge ? 1.0F : left / edge;
    }

    /// The width of the soft edge (Media::trans_in_border, pixels of the root layout) as share of the way.
    double wipeEdge(int border, std::string_view wipe, const Region &region, const RootLayout &root);
}

#endif // GARLIC_CORE_SMIL_WIPE_HPP
