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
#include "wipe.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace garlic::core::smil
{
    namespace
    {
        constexpr int short_side = 8;  // squares of a snakeWipe
        constexpr int max_side   = 64; // of a very long region, e.g. a ticker

        struct Grid
        {
            int columns = 0;
            int rows    = 0;
        };

        Grid snakeGrid(double aspect)
        {
            auto along = [](double ratio) { return std::clamp(static_cast<int>(std::lround(short_side * ratio)), short_side, max_side); };
            return aspect >= 1 ? Grid{along(aspect), short_side} : Grid{short_side, along(1 / aspect)};
        }

        /// The squares in the order the snake takes them (column, row)
        std::vector<std::pair<int, int>> snakePath(std::string_view subtype, const Grid &grid)
        {
            std::vector<std::pair<int, int>> path;
            if (subtype.ends_with("Diagonal")) // from the corner, the diagonals in turn up and down
            {
                for (int diagonal = 0; diagonal < grid.columns + grid.rows - 1; ++diagonal)
                    for (int i = 0; i <= diagonal; ++i)
                    {
                        int row    = diagonal % 2 == 0 ? diagonal - i : i;
                        int column = diagonal - row;
                        if (row < grid.rows && column < grid.columns)
                            path.emplace_back(column, row);
                    }
                for (auto &[column, row] : path)
                {
                    if (subtype.contains("Right"))
                        column = grid.columns - 1 - column;
                    if (subtype.starts_with("bottom"))
                        row = grid.rows - 1 - row;
                }
                return path;
            }
            bool vertical = subtype == "topLeftVertical";
            int  lines    = vertical ? grid.columns : grid.rows;
            int  length   = vertical ? grid.rows : grid.columns;
            for (int line = 0; line < lines; ++line)
                for (int i = 0; i < length; ++i)
                {
                    int at = line % 2 == 0 ? i : length - 1 - i;
                    path.emplace_back(vertical ? line : at, vertical ? at : line);
                }
            return path;
        }

        /// irisWipe and clockWipe: x and y from the center, -0.5 to 0.5
        double timeAt(std::string_view subtype, double x, double y, double aspect)
        {
            if (subtype == "rectangle")
                return 2 * std::max(std::abs(x), std::abs(y));
            if (subtype == "diamond")
                return std::abs(x) + std::abs(y);
            double start = subtype == "clockwiseThree" ? 0.25 : subtype == "clockwiseSix" ? 0.5 : subtype == "clockwiseNine" ? 0.75 : 0;
            double turn  = std::atan2(x * aspect, -y) / (2 * std::numbers::pi) - start; // clockwise from twelve
            return turn - std::floor(turn);
        }

        constexpr std::string_view reverse_suffix = " reverse";
    }

    bool isBarWipe(std::string_view wipe)
    {
        return wipe == "leftToRight" || wipe == "rightToLeft" || wipe == "topToBottom" || wipe == "bottomToTop";
    }

    WipeMap wipeMap(std::string_view wipe, double aspect)
    {
        constexpr int size = 320; // of the long side

        bool reverse = wipe.ends_with(reverse_suffix);
        if (reverse)
            wipe.remove_suffix(reverse_suffix.size());
        aspect = std::clamp(aspect, 0.01, 100.0);

        WipeMap map;
        auto    fill = [&](auto &&time)
        {
            map.time.reserve(static_cast<std::size_t>(map.width) * map.height);
            for (int row = 0; row < map.height; ++row)
                for (int column = 0; column < map.width; ++column)
                    map.time.push_back(static_cast<std::uint16_t>(std::lround(std::clamp(time(column, row), 0.0, 1.0) * 65535)));
        };

        if (wipe.starts_with("topLeft") || wipe.ends_with("Diagonal"))
        {
            Grid                grid  = snakeGrid(aspect);
            int                 scale = std::max(size / std::max(grid.columns, grid.rows), 4);
            auto                path  = snakePath(wipe, grid);
            std::vector<double> order(path.size());
            for (std::size_t i = 0; i < path.size(); ++i)
                order[path[i].second * grid.columns + path[i].first] =
                    static_cast<double>(reverse ? path.size() - 1 - i : i) / static_cast<double>(path.size());
            map.width  = grid.columns * scale;
            map.height = grid.rows * scale;
            fill([&](int column, int row) { return order[row / scale * grid.columns + column / scale]; });
            return map;
        }

        map.width  = aspect >= 1 ? size : std::max(static_cast<int>(std::lround(size * aspect)), 8);
        map.height = aspect >= 1 ? std::max(static_cast<int>(std::lround(size / aspect)), 8) : size;
        fill(
            [&](int column, int row)
            {
                double time = timeAt(wipe, (column + 0.5) / map.width - 0.5, (row + 0.5) / map.height - 0.5, aspect);
                return reverse ? 1 - time : time;
            });
        return map;
    }

    double wipeEdge(int border, std::string_view wipe, const Region &region, const RootLayout &root)
    {
        double width  = region.width * root.width;
        double height = region.height * root.height;
        if (wipe.empty() || width <= 0 || height <= 0)
            return 0;
        if (isBarWipe(wipe))
            return border / (wipe == "leftToRight" || wipe == "rightToLeft" ? width : height);

        double side = std::min(width, height);
        if (wipe.starts_with("clockwise")) // on a circle of half the height
            return std::max(border / (side / 2 * std::numbers::pi), 0.01);
        if (wipe.starts_with("rectangle") || wipe.starts_with("diamond")) // from the center to the nearer side
            return std::max(border / (side / 2), 0.01); // never quite hard: smooth slanted edges
        Grid grid = snakeGrid(width / height);
        return border / (side / short_side) / (grid.columns * grid.rows); // squares that change at a time
    }
}
