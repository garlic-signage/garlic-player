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
#include "smil/wipe.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>

using namespace garlic::core::smil;

namespace
{
    /// The time at a point of the region, x and y from 0 to 1
    double at(const WipeMap &map, double x, double y)
    {
        int column = std::min(static_cast<int>(x * map.width), map.width - 1);
        int row    = std::min(static_cast<int>(y * map.height), map.height - 1);
        return map.time.at(static_cast<std::size_t>(row) * map.width + column) / 65535.0;
    }
    constexpr double wide = 16.0 / 9;
}

TEST_CASE("irisWipe: from the center to the sides, reverse from the sides to the center")
{
    auto rectangle = wipeMap("rectangle", wide);
    CHECK(rectangle.width == 320);
    CHECK(rectangle.height == 180);
    CHECK(at(rectangle, 0.5, 0.5) < 0.02);
    CHECK(at(rectangle, 0.75, 0.5) == doctest::Approx(0.5).epsilon(0.02));
    CHECK(at(rectangle, 0.75, 0.75) == doctest::Approx(0.5).epsilon(0.02));
    CHECK(at(rectangle, 0, 0) > 0.98);
    auto diamond = wipeMap("diamond", wide);
    CHECK(at(diamond, 0.75, 0.75) == doctest::Approx(0.5).epsilon(0.02));
    CHECK(at(diamond, 0.5, 0) == doctest::Approx(0.5).epsilon(0.02));
    CHECK(at(diamond, 1, 1) > 0.98);
    CHECK(at(wipeMap("diamond reverse", wide), 1, 1) < 0.02);
    CHECK(at(wipeMap("rectangle reverse", wide), 0.5, 0.5) > 0.98);
}

TEST_CASE("clockWipe: like the hand of a clock, also in a region that is no square")
{
    auto twelve = wipeMap("clockwiseTwelve", wide);
    CHECK(at(twelve, 0.51, 0.1) < 0.02);
    CHECK(at(twelve, 0.9, 0.5) == doctest::Approx(0.25).epsilon(0.02));
    CHECK(at(twelve, 0.5, 0.9) == doctest::Approx(0.5).epsilon(0.02));
    CHECK(at(twelve, 0.1, 0.5) == doctest::Approx(0.75).epsilon(0.02));
    CHECK(at(twelve, 0.5 + 0.2 / wide, 0.3) == doctest::Approx(0.125).epsilon(0.03)); // half past one: 45 degrees
    CHECK(at(wipeMap("clockwiseThree", wide), 0.5, 0.9) == doctest::Approx(0.25).epsilon(0.02));
    CHECK(at(wipeMap("clockwiseSix", wide), 0.1, 0.5) == doctest::Approx(0.25).epsilon(0.02));
    CHECK(at(wipeMap("clockwiseNine", wide), 0.5, 0.1) == doctest::Approx(0.25).epsilon(0.03));
    CHECK(at(wipeMap("clockwiseTwelve reverse", wide), 0.1, 0.5) == doctest::Approx(0.25).epsilon(0.02));
}

TEST_CASE("snakeWipe: square after square, each one next to the one before")
{
    std::map<std::string, std::pair<double, double>> first = { // the corner where it starts
        {"topLeftHorizontal", {0, 0}},    {"topLeftVertical", {0, 0}},      {"topLeftDiagonal", {0, 0}},
        {"topRightDiagonal", {1, 0}},     {"bottomRightDiagonal", {1, 1}},  {"bottomLeftDiagonal", {0, 1}},
    };
    for (const auto &[wipe, corner] : first)
        for (double aspect : {wide, 1.0, 0.5, 40.0})
        {
            CAPTURE(wipe);
            CAPTURE(aspect);
            auto map = wipeMap(wipe, aspect);
            CHECK(at(map, corner.first, corner.second) == 0);
            CHECK(at(wipeMap(wipe + " reverse", aspect), corner.first, corner.second) > 0.98);

            std::set<std::uint16_t>           times(map.time.begin(), map.time.end());
            std::map<std::uint16_t, std::pair<int, int>> place; // the first point of each square
            for (int i = static_cast<int>(map.time.size()) - 1; i >= 0; --i)
                place[map.time[i]] = {i % map.width, i / map.width};
            int  square = std::min(map.width, map.height) / 8;
            bool joined = true;
            for (auto it = place.begin(), next = std::next(it); next != place.end(); ++it, ++next)
                joined &= std::abs(it->second.first - next->second.first) <= square &&
                          std::abs(it->second.second - next->second.second) <= square;
            CHECK(joined);
            CHECK(times.size() == static_cast<std::size_t>(map.width / square) * (map.height / square));
        }
    auto down = wipeMap("topLeftVertical", wide), across = wipeMap("topLeftHorizontal", wide);
    CHECK(at(down, 0, 1) < at(down, 1, 0));
    CHECK(at(across, 1, 0) < at(across, 0, 1));
}

TEST_CASE("wipeProgress: all old at the beginning, all new at the end")
{
    for (float edge : {0.0F, 0.01F, 0.5F})
    {
        CAPTURE(edge);
        CHECK(wipeProgress(0, 0, edge) == 0);
        CHECK(wipeProgress(65535, 0, edge) == 0);
        CHECK(wipeProgress(0, 1, edge) == 1);
        CHECK(wipeProgress(65000, 1, edge) == doctest::Approx(1).epsilon(0.02));
    }
    CHECK(wipeProgress(32768, 0.5F, 0.5F) == doctest::Approx(0.5).epsilon(0.01));
}

TEST_CASE("wipeEdge: pixels of the root layout as share of the way")
{
    RootLayout root;
    root.width  = 1600;
    root.height = 800;
    Region whole;
    CHECK(wipeEdge(100, "topToBottom", whole, root) == doctest::Approx(0.125));
    CHECK(wipeEdge(100, "rectangle", whole, root) == doctest::Approx(0.25));
    CHECK(wipeEdge(0, "diamond reverse", whole, root) == doctest::Approx(0.01));
    CHECK(wipeEdge(100, "clockwiseSix", whole, root) == doctest::Approx(0.0796).epsilon(0.01));
    CHECK(wipeEdge(100, "topLeftDiagonal", whole, root) == doctest::Approx(1.0 / 128)); // one square of 16 x 8
    CHECK(wipeEdge(0, "topLeftDiagonal", whole, root) == 0);
    CHECK(wipeEdge(100, "", whole, root) == 0);
}
