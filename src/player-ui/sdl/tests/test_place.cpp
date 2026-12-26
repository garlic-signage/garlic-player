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

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using player::place;
using player::wipeBands;

namespace
{
    const SDL_FRect area{100, 50, 400, 200}; // a region of 400 × 200 at 100, 50

    bool same(const SDL_FRect &a, const SDL_FRect &b)
    {
        return a.x == doctest::Approx(b.x) && a.y == doctest::Approx(b.y) && a.w == doctest::Approx(b.w) &&
               a.h == doctest::Approx(b.h);
    }
}

TEST_CASE("fit: fill stretches, meet keeps the aspect inside, slice covers, without fit the original size")
{
    CHECK(same(place(area, 100, 100, "fill", "topleft"), {100, 50, 400, 200}));
    CHECK(same(place(area, 100, 100, "meet", "topleft"), {100, 50, 200, 200}));
    CHECK(same(place(area, 100, 100, "slice", "topleft"), {100, 50, 400, 400}));
    CHECK(same(place(area, 100, 100, "", "topleft"), {100, 50, 100, 100}));
    CHECK(same(place(area, 100, 100, "meetbest", "topleft"), {100, 50, 100, 100})); // smaller: never enlarged
    CHECK(same(place(area, 800, 800, "meetbest", "topleft"), {100, 50, 200, 200})); // larger: like meet
}

TEST_CASE("mediaAlign: the 9 positions, topLeft if unknown (garlic-lib)")
{
    // 100 × 100 in 400 × 200: 300 free across, 100 free down
    CHECK(same(place(area, 100, 100, "", "topleft"), {100, 50, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "topmid"), {250, 50, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "topright"), {400, 50, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "midleft"), {100, 100, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "center"), {250, 100, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "midright"), {400, 100, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "bottomleft"), {100, 150, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "bottommid"), {250, 150, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "bottomright"), {400, 150, 100, 100}));
    CHECK(same(place(area, 100, 100, "", "nonsense"), {100, 50, 100, 100}));
}

TEST_CASE("barWipe: a hard edge")
{
    SDL_Rect whole{100, 50, 400, 200};
    auto     one = [&](const char *wipe, float share, bool out, SDL_Rect expected)
    {
        auto bands = wipeBands(whole, wipe, 0, share, out);
        return bands.size() == 1 && bands[0].opacity == 1 && SDL_RectsEqual(&bands[0].area, &expected);
    };
    CHECK(one("leftToRight", 0.25F, false, {100, 50, 100, 200}));
    CHECK(one("leftToRight", 0.25F, true, {200, 50, 300, 200}));
    CHECK(one("rightToLeft", 0.25F, false, {400, 50, 100, 200}));
    CHECK(one("rightToLeft", 0.25F, true, {100, 50, 300, 200}));
    CHECK(one("topToBottom", 0.25F, false, {100, 50, 400, 50}));
    CHECK(one("topToBottom", 0.25F, true, {100, 100, 400, 150}));
    CHECK(one("bottomToTop", 0.25F, false, {100, 200, 400, 50}));
    CHECK(one("bottomToTop", 0.25F, true, {100, 50, 400, 150}));
    CHECK(one("leftToRight", 0, true, whole));
    CHECK(wipeBands(whole, "leftToRight", 0, 1, true).empty());
    CHECK(wipeBands(whole, "leftToRight", 0, 0, false).empty());
}

TEST_CASE("barWipe: a soft edge comes in from outside, both media together are always complete")
{
    SDL_Rect whole{100, 50, 400, 200};
    for (const char *wipe : {"leftToRight", "rightToLeft", "topToBottom", "bottomToTop"})
    {
        CAPTURE(wipe);
        auto start = wipeBands(whole, wipe, 0.5F, 0, true);
        REQUIRE(start.size() == 1);
        CHECK(SDL_RectsEqual(&start[0].area, &whole));
        CHECK(wipeBands(whole, wipe, 0.5F, 1, true).empty());

        for (float share : {0.1F, 0.5F, 0.77F})
        {
            CAPTURE(share);
            auto across = std::string(wipe) == "leftToRight" || std::string(wipe) == "rightToLeft";
            std::vector<float> sum(across ? 400 : 200, 0);
            std::vector<int>   covered(sum.size(), 0);
            for (bool out : {true, false})
                for (const auto &band : wipeBands(whole, wipe, 0.5F, share, out))
                    for (int i = 0; i < (across ? band.area.w : band.area.h); ++i)
                    {
                        std::size_t at = (across ? band.area.x - whole.x : band.area.y - whole.y) + i;
                        sum.at(at) += band.opacity;
                        covered.at(at) += out ? 1 : 100;
                    }
            CHECK(std::ranges::all_of(sum, [](float s) { return std::abs(s - 1) < 0.001F; }));
            CHECK(std::ranges::all_of(covered, [](int c) { return c % 100 <= 1 && c / 100 <= 1; })); // no overlap
        }
    }
    // in the middle of the way the middle of the region is half through; behind the edge only the new one
    auto bands = wipeBands(whole, "leftToRight", 0.5F, 0.5F, true);
    CHECK(bands.front().area.x == 200);
    CHECK(bands.front().opacity < 0.02F);
    CHECK(bands.back().area.x == 400);
    CHECK(bands.back().opacity == 1);
}

TEST_CASE("video like a 16:9 film: meet with mediaAlign puts it to that side, slice is cut on the other")
{
    // 1920 × 1080 in 400 × 200: meet is 355.6 × 200, 44.4 free across
    CHECK(same(place(area, 1920, 1080, "meet", "midleft"), {100, 50, 355.5556F, 200}));
    CHECK(same(place(area, 1920, 1080, "meet", "midright"), {144.4444F, 50, 355.5556F, 200}));
    // slice is 400 × 225: 25 too high, bottomMid cuts it at the top
    CHECK(same(place(area, 1920, 1080, "slice", "bottommid"), {100, 25, 400, 225}));
}
