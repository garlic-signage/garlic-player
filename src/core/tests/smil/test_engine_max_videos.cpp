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
#include "engine_runner.hpp"

using namespace garlic::core::smil;
using namespace garlic::core::tests;
using namespace std::chrono_literals;

namespace
{
    constexpr std::string_view regions = R"(<layout><root-layout width="200" height="100"/>
        <region xml:id="left" width="100" height="100" z-index="0"/>
        <region xml:id="right" left="100" width="100" height="100" z-index="1"/></layout>)";

    EngineRunner limited(std::string_view body, std::size_t max_videos = 1)
    {
        EngineRunner runner      = EngineRunner::body(body, regions);
        runner.config.max_videos = max_videos;
        return runner;
    }

    std::size_t count(const std::string &text, std::string_view part)
    {
        std::size_t found = 0;
        for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
            ++found;
        return found;
    }

    void checkReleased(const EngineRunner &runner)
    {
        for (const auto &[src, uses] : runner.media.in_use)
            CHECK_MESSAGE(uses == 0, src);
    }
}

TEST_CASE("max_videos: the newer video interrupts, the old one is a still image until the new one ends")
{
    auto runner = limited(R"(<par>
        <seq><video xml:id="a" src="a" region="left"/><img xml:id="i" src="i" region="left" dur="2s"/></seq>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)");
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    CHECK(runner.run(8s) == "0s start a | 3s freeze a | 3s start b | 7s stop b | 7s stop a | 7s start i");
}

TEST_CASE("max_videos 0: no limit, as before")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left"/>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)", 0);
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    CHECK(runner.run(9s) == "0s start a | 3s start b | 7s stop b");
}

TEST_CASE("max_videos: a dur still decides the end of the interrupted video")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left" dur="5s"/>
        <video xml:id="b" src="b" region="right" begin="3s"/>
        <img xml:id="i" src="i" region="left" dur="1s" begin="a.end"/></par>)");
    runner.media_length = {{"a", 20s}, {"b", 10s}};
    CHECK(runner.run(12s) ==
          "0s start a | 3s freeze a | 3s start b | 5s stop a | 5s start i | 6s stop i");
}

TEST_CASE("max_videos: images, audio and web pages do not count")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left"/><audio xml:id="s" src="s" begin="1s"/>
        <img xml:id="i" src="i" region="right" dur="2s" begin="1s"/></par>)");
    runner.media_length = {{"a", 6s}, {"s", 2s}};
    CHECK(runner.run(5s).find("freeze") == std::string::npos);
}

TEST_CASE("max_videos 2: the third video interrupts the one that plays the longest")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a"/><video xml:id="b" src="b" begin="1s"/>
        <video xml:id="c" src="c" begin="2s"/></par>)", 2);
    runner.media_length = {{"a", 20s}, {"b", 20s}, {"c", 3s}};
    CHECK(runner.run(6s) == "0s start a | 1s start b | 2s freeze a | 2s start c | 5s stop c | 5s stop a");
}

TEST_CASE("max_videos: a video in several regions counts once per region")
{
    auto body = R"(<par><video xml:id="a" src="a" region="x"/><video xml:id="b" src="b" region="y" begin="1s"/></par>)";
    auto head = R"(<layout><region regionName="x"/><region regionName="x"/><region regionName="y"/></layout>)";
    for (std::size_t max : {2U, 3U})
    {
        auto runner              = EngineRunner::body(body, head);
        runner.config.max_videos = max;
        runner.media_length      = {{"a", 9s}, {"b", 9s}};
        CHECK((runner.run(2s) == "0s start a | 1s freeze a | 1s start b") == (max == 2));
    }
}

TEST_CASE("max_videos: of two that start together the player gets only the last, the other one is not logged")
{
    auto runner = limited(R"(<par>
        <video xml:id="a" src="a" region="left"><param name="logContentId" value="log-a"/></video>
        <video xml:id="b" src="b" region="right"><param name="logContentId" value="log-b"/></video></par>)");
    runner.media_length = {{"a", 3s}, {"b", 3s}};
    CHECK(runner.run(2s) == "0s start b");
    runner.runFor(2900ms);
    runner.engine->stop();
    runner.collect();
    CHECK(runner.playLog().find("log-a") == std::string::npos);
    CHECK(count(runner.playLog(), "log-b") == 1);
    checkReleased(runner);
}

TEST_CASE("max_videos: an interrupted video is in the play log once")
{
    auto runner = limited(R"(<par>
        <video xml:id="a" src="a" region="left"><param name="logContentId" value="log-a"/></video>
        <video xml:id="b" src="b" region="right" begin="2s"/><img src="i" dur="60s"/></par>)");
    runner.media_length = {{"a", 9s}, {"b", 3s}};
    runner.run(10s);
    CHECK(count(runner.playLog(), "log-a") == 1);
}

TEST_CASE("max_videos: two zones with videos in a loop take turns, never two at once, no loop without time")
{
    auto runner = limited(R"(<par>
        <seq repeatCount="indefinite"><video xml:id="a1" src="a1" region="left"/><video xml:id="a2" src="a2" region="left"/></seq>
        <seq repeatCount="indefinite"><video xml:id="b1" src="b1" region="right"/><video xml:id="b2" src="b2" region="right"/></seq>
        </par>)");
    runner.media_length = {{"a1", 3s}, {"a2", 3s}, {"b1", 3s}, {"b2", 3s}};
    std::string seen = runner.run(60s);
    CAPTURE(seen);
    CHECK(count(seen, "start a") >= 9);
    CHECK(count(seen, "start b") >= 9);
    CHECK(count(seen, "start") <= 21);
    runner.engine->stop();
    runner.collect();
    checkReleased(runner);
}

TEST_CASE("max_videos: repeatCount goes on with a new start after the interruption")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left" repeatCount="indefinite"/>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)");
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    CHECK(runner.run(18s) == "0s start a | 3s freeze a | 3s start b | 7s stop b | 7s start a | 7s stop a | 17s repeat a");
}

TEST_CASE("max_videos: repeatCount with dur starts the next pass anew and interrupts the other one")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left" dur="5s" repeatCount="2"/>
        <video xml:id="b" src="b" region="right" begin="3s" dur="20s"/></par>)");
    runner.media_length = {{"a", 30s}, {"b", 30s}};
    CHECK(runner.run(12s) ==
          "0s start a | 3s freeze a | 3s start b | 5s freeze b | 5s start a | 5s stop a | 10s stop a");
}

TEST_CASE("max_videos: repeatCount of an interrupted video whose file is gone ends")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left" repeatCount="indefinite"/>
        <video xml:id="b" src="b" region="right" begin="3s"/><img xml:id="i" src="i" dur="60s"/></par>)");
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    runner.run(4s);
    runner.media.missing.insert("a");
    CHECK(runner.runFor(20s).ends_with("7s stop b | 7s stop a"));
    CHECK(runner.media.in_use["a"] == 0);
}

TEST_CASE("max_videos: a video paused in an excl gives its decoder away and ends at its resume")
{
    auto runner = limited(R"(<excl><priorityClass peers="pause">
        <video xml:id="a" src="a" begin="0s"/><video xml:id="b" src="b" begin="3s"/></priorityClass></excl>)");
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    std::string seen = runner.run(7s);
    CAPTURE(seen);
    CHECK(seen.starts_with("0s start a | 3s freeze a | 3s start b | 7s stop b | 7s stop a"));
    CHECK(seen.find("pause") == std::string::npos);
    CHECK(seen.find("resume") == std::string::npos);
}

TEST_CASE("max_videos: a video paused for an image keeps its decoder and resumes")
{
    auto runner = limited(R"(<excl><priorityClass peers="pause">
        <video xml:id="a" src="a" begin="0s"/><img xml:id="i" src="i" begin="3s" dur="2s"/></priorityClass></excl>)");
    CHECK(runner.run(6s) == "0s start a | 3s pause a | 3s start i | 5s stop i | 5s resume a");
}

TEST_CASE("max_videos: late reports of an interrupted video count for nothing")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left"/>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)");
    runner.media_length = {{"b", 4s}};
    runner.run(4s);
    runner.engine->mediaFinished(runner.starts.at(0).id);
    runner.engine->mediaFailed(runner.starts.at(0).id);
    CHECK(runner.runFor(5s) == "0s start a | 3s freeze a | 3s start b");
}

TEST_CASE("max_videos: with fill the still image stays after the end, one freeze only")
{
    auto runner = limited(R"(<par><seq fillDefault="transition"><video xml:id="a" src="a" region="left"/>
        <img xml:id="i" src="i" region="left" dur="2s"/></seq>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)");
    runner.media_length = {{"a", 10s}, {"b", 4s}};
    CHECK(runner.run(8s) == "0s start a | 3s freeze a | 3s start b | 7s stop b | 7s start i | 7s stop a");
}

TEST_CASE("max_videos: stop() while a video is interrupted")
{
    auto runner = limited(R"(<par><video xml:id="a" src="a" region="left"/>
        <video xml:id="b" src="b" region="right" begin="3s"/></par>)");
    runner.run(4s);
    runner.engine->stop();
    runner.collect();
    CHECK_FALSE(runner.engine->nextDeadline().has_value());
    checkReleased(runner);
}
