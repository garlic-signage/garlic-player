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
#include "smil/wipe.hpp"

using namespace garlic::core::smil;
using namespace garlic::core::tests;
using namespace std::chrono_literals;

namespace
{
    Fill fillOf(std::string_view element)
    {
        Container   body = parseBody(element);
        const Node &node = body.children.at(0);
        if (const auto *media = std::get_if<Media>(&node))
            return media->timing.fill;
        return std::get<Container>(node).timing.fill;
    }
}

// ------------------------------------------------------------------ parser

TEST_CASE("fill: values, missing and unreadable ones")
{
    CHECK(fillOf(R"(<img src="a" dur="1s"/>)") == Fill::Remove);
    CHECK(fillOf(R"(<video src="a"/>)") == Fill::Remove); // no auto by itself, unlike SMIL
    CHECK(fillOf(R"(<img src="a" dur="1s" fill="remove"/>)") == Fill::Remove);
    CHECK(fillOf(R"(<img src="a" dur="1s" fill="freeze"/>)") == Fill::Freeze);
    CHECK(fillOf(R"(<img src="a" dur="1s" fill="hold"/>)") == Fill::Hold);
    CHECK(fillOf(R"(<img src="a" dur="1s" fill="transition"/>)") == Fill::Transition);
    CHECK(fillOf(R"(<img src="a" dur="1s" fill="garbage"/>)") == Fill::Remove);
    CHECK(fillOf(R"(<seq fill="hold"/>)") == Fill::Hold);
}

TEST_CASE("fill auto: freeze only without dur, end and repeatCount")
{
    CHECK(fillOf(R"(<video src="a" fill="auto"/>)") == Fill::Freeze);
    CHECK(fillOf(R"(<video src="a" fill="auto" dur="1s"/>)") == Fill::Remove);
    CHECK(fillOf(R"(<video src="a" fill="auto" end="1s"/>)") == Fill::Remove);
    CHECK(fillOf(R"(<video src="a" fill="auto" repeatCount="2"/>)") == Fill::Remove);
}

TEST_CASE("fillDefault: counts for the element itself and is inherited until another one")
{
    CHECK(fillOf(R"(<video src="a" fillDefault="hold"/>)") == Fill::Hold);

    Container body = parseBody(R"(
        <seq fillDefault="transition">
            <img src="a" dur="1s"/>
            <img src="b" dur="1s" fill="remove"/>
            <img src="c" dur="1s" fill="default"/>
            <par fillDefault="freeze"><img src="d" dur="1s"/></par>
            <seq fillDefault="inherit"><img src="e" dur="1s"/></seq>
            <excl><img src="f" dur="1s"/></excl>
            <excl><priorityClass fillDefault="hold"><img src="g" dur="1s"/></priorityClass></excl>
            <img src="h" dur="1s"/>
        </seq>
        <img src="i" dur="1s"/>)");
    const Container &seq   = container(body.children.at(0));
    auto             child = [](const Container &c, std::size_t i) { return std::get<Media>(c.children.at(i)).timing.fill; };
    CHECK(seq.timing.fill == Fill::Transition);
    CHECK(child(seq, 0) == Fill::Transition);
    CHECK(child(seq, 1) == Fill::Remove);
    CHECK(child(seq, 2) == Fill::Transition);
    CHECK(container(seq.children.at(3)).timing.fill == Fill::Freeze);
    CHECK(child(container(seq.children.at(3)), 0) == Fill::Freeze);
    CHECK(child(container(seq.children.at(4)), 0) == Fill::Transition);
    CHECK(child(container(container(seq.children.at(5)).children.at(0)), 0) == Fill::Transition);
    CHECK(child(container(container(seq.children.at(6)).children.at(0)), 0) == Fill::Hold);
    CHECK(child(seq, 7) == Fill::Transition);
    CHECK(child(body, 1) == Fill::Remove);
}

// ------------------------------------------------------------------ engine

TEST_CASE("freeze in a seq: until the next one begins, its stop comes after the start")
{
    auto runner = EngineRunner::body(R"(
        <video xml:id="a" src="a.mp4" fill="freeze"/>
        <img xml:id="b" src="b.jpg" dur="2s" fill="freeze"/>)");
    runner.media_length["a.mp4"] = 3s;
    // the body has no fill: b goes with its end
    CHECK(runner.run(10s) == "0s start a | 3s freeze a | 3s start b | 3s stop a | 5s freeze b | 5s stop b");
    CHECK(runner.media.in_use["a.mp4"] == 0); // released with the freeze
}

TEST_CASE("freeze bridges skipped elements")
{
    auto runner = EngineRunner::body(R"(
        <img xml:id="a" src="a.jpg" dur="1s" fill="freeze"/>
        <img xml:id="gone" src="gone.jpg" dur="5s"/>
        <img xml:id="b" src="b.jpg" dur="1s"/>)");
    runner.media.missing = {"gone.jpg"};
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 1.100s start b | 1.100s stop a | 2.100s stop b");
}

TEST_CASE("freeze in a par: until the par ends")
{
    auto runner = EngineRunner::body(R"(<par>
        <img xml:id="a" src="a.jpg" dur="1s" fill="freeze"/>
        <img xml:id="b" src="b.jpg" begin="2s" dur="2s"/>
    </par>)");
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 2s start b | 4s stop b | 4s stop a");
}

TEST_CASE("freeze in a par: a new interval of the same element replaces its picture")
{
    auto runner = EngineRunner::body(R"(<par dur="6s"><img xml:id="a" src="a.jpg" begin="0s;3s" dur="1s" fill="freeze"/></par>)");
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 3s start a | 3s stop a | 4s freeze a | 6s stop a");
}

TEST_CASE("hold in a seq: until the seq ends")
{
    auto runner = EngineRunner::body(R"(
        <img xml:id="a" src="a.jpg" dur="1s" fill="hold"/>
        <img xml:id="b" src="b.jpg" dur="1s"/>
        <img xml:id="c" src="c.jpg" dur="1s"/>)");
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 1s start b | 2s stop b | 2s start c | 3s stop c | 3s stop a");
}

TEST_CASE("transition: a repeating seq never goes without a picture")
{
    auto runner = EngineRunner::body(R"(<seq repeatCount="indefinite" fillDefault="transition">
        <video xml:id="a" src="a.mp4"/>
        <video xml:id="b" src="b.mp4"/>
    </seq>)");
    runner.media_length = {{"a.mp4", 2s}, {"b.mp4", 2s}};
    CHECK(runner.run(5s) == "0s start a | 2s freeze a | 2s start b | 2s stop a | 4s freeze b | 4s start a | 4s stop b");
}

TEST_CASE("freeze in a repeating seq: the last one goes with the run, but after the start of the next")
{
    auto runner = EngineRunner::body(R"(<seq repeatCount="2"><img xml:id="a" src="a.jpg" dur="1s" fill="freeze"/></seq>)");
    CHECK(runner.run(5s) == "0s start a | 1s freeze a | 1s start a | 1s stop a | 2s freeze a | 2s stop a");
}

TEST_CASE("transition: only a medium in the same region replaces the picture, audio does not")
{
    auto runner = EngineRunner::body(R"(<par dur="9s">
        <img xml:id="a" src="a.jpg" region="left" dur="1s" fill="transition"/>
        <img xml:id="right" src="r.jpg" region="right" begin="2s" dur="1s"/>
        <audio xml:id="sound" src="s.mp3" region="left" begin="3s" dur="1s"/>
        <img xml:id="b" src="b.jpg" region="left" begin="4s" dur="1s"/>
    </par>)", R"(<layout><region xml:id="left"/><region xml:id="right"/></layout>)");
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 2s start right | 3s stop right | 3s start sound | 4s stop sound | "
                             "4s start b | 4s stop a | 5s stop b");
}

TEST_CASE("the end of a container: its own fill decides about everything in it")
{
    const char *body = R"(
        <par dur="2s" {}>
            <img xml:id="a" src="a.jpg" dur="1s" fill="freeze"/>
            <img xml:id="b" src="b.jpg" dur="9s" fill="freeze"/>
            <img xml:id="c" src="c.jpg" dur="9s"/>
        </par>
        <img xml:id="next" src="n.jpg" dur="1s"/>)";
    auto with = [&](const char *fill)
    {
        std::string text = body;
        return EngineRunner::body(text.replace(text.find("{}"), 2, fill)).run(10s);
    };
    CHECK(with("") == "0s start a | 0s start b | 0s start c | 1s freeze a | 2s stop b | 2s stop c | 2s start next | 2s stop a | 3s stop next");
    CHECK(with(R"(fill="freeze")") == "0s start a | 0s start b | 0s start c | 1s freeze a | 2s freeze b | 2s freeze c | "
                                      "2s start next | 2s stop a | 2s stop b | 2s stop c | 3s stop next");
}

TEST_CASE("transition: across nested and cut containers")
{
    auto runner = EngineRunner::body(R"(<seq repeatCount="indefinite" fillDefault="transition">
        <seq dur="2s"><video xml:id="a" src="a.mp4"/></seq>
        <par><seq><img xml:id="b" src="b.jpg" dur="1s"/></seq></par>
    </seq>)");
    CHECK(runner.run(3500ms) == "0s start a | 2s freeze a | 2s start b | 2s stop a | 3s freeze b | 3s start a | 3s stop b");
}

TEST_CASE("transition: a run cut by dur keeps the picture for the next run, freeze does not")
{
    auto with = [](const std::string &fill)
    {
        return EngineRunner::body(R"(<seq dur="2s" repeatCount="2"><video xml:id="a" src="a.mp4" fill=")" + fill +
                                  R"("/></seq>)").run(5s);
    };
    CHECK(with("transition") == "0s start a | 2s freeze a | 2s start a | 2s stop a | 4s stop a");
    CHECK(with("freeze") == "0s start a | 2s stop a | 2s start a | 4s stop a");
}

TEST_CASE("fill of the body: the last picture stays after the end, stop() removes it")
{
    auto runner = EngineRunner::body(R"(<seq fill="freeze"><img xml:id="a" src="a.jpg" dur="1s" fill="freeze"/></seq>)");
    runner.document.body.timing.fill = Fill::Freeze;
    CHECK(runner.run(10s) == "0s start a | 1s freeze a");
    runner.engine->stop();
    CHECK(runner.engine->nextDeadline() == runner.clock.monotonic());
    CHECK(runner.runFor(11s) == "0s start a | 1s freeze a | 10s stop a");
    CHECK_FALSE(runner.engine->nextDeadline().has_value());
}

TEST_CASE("stop() freezes nothing")
{
    auto runner = EngineRunner::body(R"(<seq fillDefault="transition"><img xml:id="a" src="a.jpg" dur="9s"/></seq>)");
    runner.run(1s);
    runner.engine->stop();
    CHECK(runner.runFor(2s) == "0s start a | 1s stop a");
}

TEST_CASE("excl: the displaced one stays until the new one is there; a resumed one removes the picture over it")
{
    auto stop = EngineRunner::body(R"(<excl fillDefault="freeze">
        <img xml:id="a" src="a.jpg" begin="0s" dur="5s"/>
        <img xml:id="b" src="b.jpg" begin="1s" dur="1s" fill="remove"/>
    </excl>)");
    CHECK(stop.run(10s) == "0s start a | 1s freeze a | 1s start b | 1s stop a | 2s stop b");

    auto pause = EngineRunner::body(R"(<excl fillDefault="transition"><priorityClass peers="pause">
        <img xml:id="a" src="a.jpg" begin="0s" dur="3s" fill="remove"/>
        <img xml:id="b" src="b.jpg" begin="1s" dur="1s"/>
    </priorityClass></excl>)");
    CHECK(pause.run(10s) == "0s start a | 1s pause a | 1s start b | 2s freeze b | 2s resume a | 2s stop b | 4s stop a");
}

TEST_CASE("media without a picture are stopped: audio and failed ones")
{
    auto runner = EngineRunner::body(R"(<seq fillDefault="freeze">
        <audio xml:id="sound" src="s.mp3" dur="1s"/>
        <video xml:id="broken" src="broken.mp4"/>
        <img xml:id="b" src="b.jpg" dur="1s" fill="remove"/>
    </seq>)");
    runner.failing = {"broken.mp4"};
    CHECK(runner.run(5s) == "0s start sound | 1s stop sound | 1s start broken | 1s stop broken | 1s start b | 2s stop b");
}

TEST_CASE("transIn, transOut: dur of the first known transition, 1 s if it has none")
{
    auto document = parse(R"(<smil><head><transition xml:id="a" type="fade" dur="500ms"/><transition id="b" type="barWipe"/>
        <transition xml:id="zero" dur="0s"/></head><body>
        <img src="1" dur="1s" transIn="a" transOut="b"/>
        <img src="2" dur="1s" transIn="unknown; b;a"/>
        <img src="3" dur="1s" transIn="zero" transOut="unknown"/></body></smil>)");
    REQUIRE(document.has_value());
    auto media = [&](std::size_t i) { return std::get<Media>(document->body.children.at(i)); };
    CHECK(media(0).trans_in == 500ms);
    CHECK(media(0).trans_out == 1s);
    CHECK(media(1).trans_in == 1s);
    CHECK(media(1).trans_out == 0s);
    CHECK(media(2).trans_in == 0s);
    CHECK(media(2).trans_out == 0s);
}

TEST_CASE("transOut without fill: frozen for the fade, stopped in the same poll after the next start")
{
    const char *head = R"(<transition xml:id="fade" dur="1s"/>)";
    auto runner = EngineRunner::body(R"(<img xml:id="a" src="a.jpg" dur="2s" transOut="fade"/>
        <audio xml:id="sound" src="s.mp3" dur="1s" transOut="fade"/>
        <img xml:id="b" src="b.jpg" dur="1s" transIn="fade" transOut="fade"/>
        <img xml:id="c" src="c.jpg" dur="1s" transIn="fade"/>)", head);
    CHECK(runner.run(10s) == "0s start a | 2s freeze a | 2s start sound | 2s stop a | 3s stop sound | 3s start b | "
                             "4s freeze b | 4s start c | 4s stop b | 5s stop c");
}

TEST_CASE("transOut with fill: frozen once")
{
    auto runner = EngineRunner::body(R"(<seq fillDefault="freeze"><img xml:id="a" src="a.jpg" dur="1s" transOut="fade"/>
        <img xml:id="b" src="b.jpg" dur="1s" fill="remove"/></seq>)", R"(<transition xml:id="fade" dur="1s"/>)");
    CHECK(runner.run(10s) == "0s start a | 1s freeze a | 1s start b | 1s stop a | 2s stop b");
}

namespace
{
    const char *const to_color = R"(<transition xml:id="black" type="fade" subtype="fadeToColor" dur="1s"/>)";
}

TEST_CASE("fadeToColor, fadeFromColor: the color, black if missing; not for other types")
{
    auto document = parse(R"(<smil><head>
        <transition xml:id="to" type="fade" subtype="fadeToColor" fadeColor="#ff0000"/>
        <transition xml:id="from" type="fade" subtype="fadeFromColor"/>
        <transition xml:id="cross" type="fade" subtype="crossfade" fadeColor="red"/>
        <transition xml:id="bar" type="barWipe" subtype="leftToRight"/></head><body>
        <img src="1" dur="1s" transIn="from" transOut="to"/>
        <img src="2" dur="1s" transIn="cross" transOut="bar"/></body></smil>)");
    REQUIRE(document.has_value());
    auto media = [&](std::size_t i) { return std::get<Media>(document->body.children.at(i)); };
    CHECK(media(0).trans_in_color == "black");
    CHECK(media(0).trans_out_color == "#ff0000");
    CHECK(media(0).trans_out == 1s);
    CHECK(media(1).trans_in_color.empty());
    CHECK(media(1).trans_out_color.empty());
    CHECK(media(1).trans_out == 1s);
}

TEST_CASE("barWipe: where the edge goes; an unknown subtype is the default one")
{
    auto document = parse(R"(<smil><head>
        <transition xml:id="default" type="barWipe" dur="2s"/>
        <transition xml:id="left" type="barWipe" subtype="leftToRight" direction="reverse"/>
        <transition xml:id="down" type="barWipe" subtype="topToBottom" direction="forward"/>
        <transition xml:id="up" type="barWipe" subtype="topToBottom" direction="reverse"/>
        <transition xml:id="unknown" type="barWipe" subtype="diagonal"/>
        <transition xml:id="fade" type="fade" subtype="crossfade" direction="reverse"/></head><body>
        <img src="1" dur="1s" transIn="default" transOut="left"/>
        <video src="2" transIn="down" transOut="up"/>
        <ref src="3" type="text/html" dur="1s" transIn="unknown" transOut="fade"/></body></smil>)");
    REQUIRE(document.has_value());
    auto media = [&](std::size_t i) { return std::get<Media>(document->body.children.at(i)); };
    CHECK(media(0).trans_in_wipe == "leftToRight");
    CHECK(media(0).trans_in == 2s);
    CHECK(media(0).trans_in_color.empty());
    CHECK(media(0).trans_out_wipe == "rightToLeft");
    CHECK(media(1).trans_in_wipe == "topToBottom");
    CHECK(media(1).trans_out_wipe == "bottomToTop");
    CHECK(media(2).trans_in_wipe == "leftToRight");
    CHECK(media(2).trans_in == 1s);
    CHECK(media(2).trans_out_wipe.empty());
}

TEST_CASE("the other wipes: type, subtype, its default and reverse")
{
    auto wipe = [](const std::string &attributes)
    {
        auto document = parse(R"(<smil><head><transition xml:id="t" )" + attributes +
                              R"(/></head><body><img src="1" dur="9s" transIn="t"/></body></smil>)");
        REQUIRE(document.has_value());
        return std::get<Media>(document->body.children.at(0)).trans_in_wipe;
    };
    CHECK(wipe(R"(type="irisWipe")") == "irisWipe rectangle");
    CHECK(wipe(R"(type="irisWipe" subtype="diamond" direction="reverse")") == "irisWipe diamond reverse");
    CHECK(wipe(R"(type="irisWipe" subtype="clockwiseSix")") == "irisWipe rectangle"); // of another type
    CHECK(wipe(R"(type="barnDoorWipe")") == "barnDoorWipe vertical");
    CHECK(wipe(R"(type="barnDoorWipe" subtype="diagonalTopLeft")") == "barnDoorWipe diagonalTopLeft");
    CHECK(wipe(R"(type="ellipseWipe" direction="reverse")") == "ellipseWipe circle reverse");
    CHECK(wipe(R"(type="ellipseWipe" subtype="horizontal")") == "ellipseWipe horizontal");
    CHECK(wipe(R"(type="diagonalWipe" subtype="topRight")") == "diagonalWipe topRight");
    CHECK(wipe(R"(type="clockWipe")") == "clockWipe clockwiseTwelve");
    CHECK(wipe(R"(type="clockWipe" subtype="clockwiseNine")") == "clockWipe clockwiseNine");
    CHECK(wipe(R"(type="snakeWipe" direction="reverse")") == "snakeWipe topLeftHorizontal reverse");
    CHECK(wipe(R"(type="snakeWipe" subtype="bottomLeftDiagonal")") == "snakeWipe bottomLeftDiagonal");
}

TEST_CASE("transIn as list: the first transition the players know")
{
    auto wipe = [](const std::string &list)
    {
        auto document = parse(R"(<smil><head>
            <transition xml:id="star" type="starWipe" dur="2s"/>
            <transition xml:id="odd" type="barWipe" subtype="diagonal" direction="reverse" dur="3s"/>
            <transition xml:id="down" type="barWipe" subtype="topToBottom" dur="4s"/>
            <transition xml:id="fade" type="fade" dur="5s"/></head><body>
            <img src="1" dur="9s" transIn=")" + list + R"("/></body></smil>)");
        REQUIRE(document.has_value());
        const auto &media = std::get<Media>(document->body.children.at(0));
        return std::format("{} {}", media.trans_in.count() / 1000, media.trans_in_wipe);
    };
    CHECK(wipe("star;down;fade") == "4 topToBottom");
    CHECK(wipe("star; fade ;down") == "5 ");
    CHECK(wipe("odd;down") == "4 topToBottom");     // an unknown subtype: the next one
    CHECK(wipe("star;odd") == "3 rightToLeft");     // nothing better: the default subtype
    CHECK(wipe("nothing;star") == "2 ");            // no known type: crossfade
    CHECK(wipe("nothing") == "0 ");
}

TEST_CASE("barWipe: borderWidth with borderColor blend is a soft edge")
{
    auto document = parse(R"(<smil><head><layout><root-layout width="1000" height="500"/>
        <region regionName="r" left="0" top="0" width="500" height="500"/></layout>
        <transition xml:id="soft" type="barWipe" borderWidth="100" borderColor="blend"/>
        <transition xml:id="down" type="barWipe" subtype="topToBottom" borderWidth="100" borderColor="blend"/>
        <transition xml:id="red" type="barWipe" borderWidth="100" borderColor="red"/>
        <transition xml:id="bad" type="barWipe" borderWidth="-5" borderColor="blend"/></head><body>
        <img src="1" dur="1s" transIn="soft" transOut="down"/>
        <img src="2" dur="1s" transIn="red" transOut="bad"/></body></smil>)");
    REQUIRE(document.has_value());
    auto        media = [&](std::size_t i) { return std::get<Media>(document->body.children.at(i)); };
    const auto &head  = document->head;
    CHECK(media(0).trans_in_border == 100);
    CHECK(media(1).trans_in_border == 0);
    CHECK(media(1).trans_out_border == 0);
    CHECK(wipeEdge(100, media(0).trans_in_wipe, head.regions.at(0), head.root_layout) == doctest::Approx(0.2));
    CHECK(wipeEdge(100, media(0).trans_out_wipe, head.regions.at(0), head.root_layout) == doctest::Approx(0.2));
    CHECK(wipeEdge(100, "leftToRight", Region{}, head.root_layout) == doctest::Approx(0.1));
}

TEST_CASE("barWipe: transOut keeps the last picture, no fadeOut before the end")
{
    auto runner = EngineRunner::body(R"(<img xml:id="a" src="a.jpg" dur="3s" transOut="wipe"/>
        <img xml:id="b" src="b.jpg" dur="1s"/>)", R"(<transition xml:id="wipe" type="barWipe" dur="1s"/>)");
    CHECK(runner.run(10s) == "0s start a | 3s freeze a | 3s start b | 3s stop a | 4s stop b");
}

TEST_CASE("fadeToColor: begins before the end of dur, only in the last pass")
{
    auto runner = EngineRunner::body(R"(<img xml:id="a" src="a.jpg" dur="3s" repeatCount="2" transOut="black"/>
        <img xml:id="b" src="b.jpg" dur="500ms" transOut="black"/>)", to_color);
    CHECK(runner.run(10s) == "0s start a | 3s repeat a | 5s fadeOut a | 6s freeze a | 6s start b | 6s fadeOut b | 6s stop a | "
                             "6.500s freeze b | 6.500s stop b");
}

TEST_CASE("fadeToColor: a video without dur, the player tells its length")
{
    auto runner = EngineRunner::body(R"(<video xml:id="a" src="a.mp4" repeatCount="2" transOut="black"/>)", to_color);
    runner.media_length["a.mp4"] = 4s;
    runner.run(0s);
    runner.engine->mediaTimeLeft(runner.starts.at(0).id, 4s);
    CHECK(runner.runFor(10s) == "0s start a | 4s repeat a | 7s fadeOut a | 8s freeze a | 8s stop a");
}

TEST_CASE("fadeToColor: an end that comes earlier voids it, a pause delays it")
{
    auto cut = EngineRunner::body(R"(<img xml:id="a" src="a.jpg" dur="5s" end="2s" transOut="black"/>)", to_color);
    CHECK(cut.run(10s) == "0s start a | 2s freeze a | 2s stop a");

    auto pause = EngineRunner::body(R"(<excl><priorityClass peers="pause">
        <img xml:id="a" src="a.jpg" begin="0s" dur="3s" transOut="black"/>
        <img xml:id="b" src="b.jpg" begin="1s" dur="4s"/></priorityClass></excl>)", to_color);
    CHECK(pause.run(10s) == "0s start a | 1s pause a | 1s start b | 5s stop b | 5s resume a | 6s fadeOut a | 7s freeze a | 7s stop a");
}

TEST_CASE("crossfade: no fadeOut, dur decides over the length of a video")
{
    auto runner = EngineRunner::body(R"(<video xml:id="a" src="a.mp4" dur="3s" transOut="fade"/>)",
                                     R"(<transition xml:id="fade" dur="1s"/>)");
    runner.run(0s);
    runner.engine->mediaTimeLeft(runner.starts.at(0).id, 2s);
    CHECK(runner.runFor(10s) == "0s start a | 3s freeze a | 3s stop a");
}

TEST_CASE("play log: a frozen medium is logged once, when it ends")
{
    auto runner = EngineRunner::body(R"(<par dur="9s"><img xml:id="a" src="a.jpg" dur="1s" fill="freeze">
        <param name="logContentId" value="42"/></img></par>)");
    runner.run(2s);
    std::string at_freeze = runner.playLog();
    CHECK(at_freeze.contains("42"));
    runner.runFor(10s);
    CHECK(runner.playLog() == at_freeze);
}
