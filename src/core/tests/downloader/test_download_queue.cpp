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
#include <doctest/doctest.h>

#include "common/memory_file_system.hpp"
#include "downloader/download_queue.hpp"
#include "fake_clock.hpp"
#include "fake_http_transport.hpp"
#include "memory_inventory.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace garlic::core::downloader;
using garlic::core::common::MemoryFileSystem;
using garlic::core::downloader::tests::FakeHttpTransport;
using garlic::core::downloader::tests::MemoryInventory;
using garlic::core::tests::FakeClock;

namespace
{
    std::string mediaUrl(int i)
    {
        return "http://example.com/media/" + std::to_string(i) + ".jpg";
    }

    struct Fixture
    {
        FakeClock                   clock;
        MemoryFileSystem            fs{clock};
        MemoryInventory             inventory;
        FakeHttpTransport           transport;
        std::vector<DownloadResult> results;

        DownloadQueue queue;

        explicit Fixture(std::size_t max_parallel = 2)
            : queue(transport, fs, inventory, clock, config(), max_parallel,
                    [this](const DownloadResult &r) { results.push_back(r); })
        {
        }

        static DownloaderConfig config()
        {
            DownloaderConfig c;
            c.cache_dir = "cache";
            return c;
        }

        /// Registers a downloadable image. A chunk size of 1 makes the download take several polls.
        void serve(const std::string &url, std::string body = "data")
        {
            FakeHttpTransport::Response r;
            r.headers.add("Content-Type", "image/jpeg");
            r.headers.add("Content-Length", std::to_string(body.size()));
            r.headers.add("ETag", "\"v1\"");
            r.body       = std::move(body);
            r.chunk_size = 1;
            transport.respond(HttpMethod::Head, url, r);
            transport.respond(HttpMethod::Get, url, r);
        }

        /// Runs until the queue is idle. Returns the highest number of parallel requests seen.
        std::size_t runUntilIdle()
        {
            std::size_t max_active = 0;
            for (int i = 0; i < 1000 && !queue.isIdle(); ++i)
            {
                max_active = std::max(max_active, transport.activeCount());
                transport.poll();
                queue.poll();
            }
            return max_active;
        }

        std::vector<std::string> finishedUrls() const
        {
            std::vector<std::string> urls;
            for (const auto &r : results)
                urls.push_back(r.url);
            return urls;
        }
    };
}

TEST_CASE("all jobs finish exactly once, in the order they were added")
{
    Fixture f(1);
    for (int i = 0; i < 3; ++i)
    {
        f.serve(mediaUrl(i));
        f.queue.add(mediaUrl(i));
    }

    f.runUntilIdle();

    CHECK(f.finishedUrls() == std::vector<std::string>{mediaUrl(0), mediaUrl(1), mediaUrl(2)});
    CHECK(std::ranges::all_of(f.results, [](const auto &r) { return r.status == DownloadStatus::Downloaded; }));
}

TEST_CASE("no more than max_parallel downloads run at the same time")
{
    for (std::size_t max_parallel : {1u, 2u, 4u})
    {
        CAPTURE(max_parallel);
        Fixture f(max_parallel);
        for (int i = 0; i < 6; ++i)
        {
            f.serve(mediaUrl(i));
            f.queue.add(mediaUrl(i));
        }

        CHECK(f.queue.runningCount() == max_parallel);
        CHECK(f.queue.pendingCount() == 6 - max_parallel);

        CHECK(f.runUntilIdle() == max_parallel);
        CHECK(f.results.size() == 6);
    }
}

TEST_CASE("firstProgress: the download that started first; nothing while none runs")
{
    Fixture f;
    f.serve(mediaUrl(1), "aaaaaaaa");     // 8 bytes, starts first
    f.serve(mediaUrl(2), "bbbbbbbbbbbb"); // 12 bytes, runs beside it
    CHECK(f.queue.firstProgress().total == 0);
    f.queue.add(mediaUrl(1));
    f.queue.add(mediaUrl(2));

    std::uint64_t max_total = 0;
    while (f.queue.runningCount() == 2 || max_total == 0)
    {
        f.transport.poll();
        f.queue.poll();
        auto progress = f.queue.firstProgress();
        max_total     = std::max(max_total, progress.total);
        if (f.queue.runningCount() == 2)
            CHECK(progress.total != 12); // while both run: the first one (8 bytes, or 0 before its HEAD)
        if (f.queue.isIdle())
            break;
    }
    f.runUntilIdle();
    CHECK(max_total >= 8);
    CHECK(f.queue.firstProgress().total == 0);
}

TEST_CASE("running: the running downloads in the order they started, with their progress")
{
    Fixture f;
    f.serve(mediaUrl(1), "aaaaaaaa");
    f.serve(mediaUrl(2), "bbbbbbbbbbbb");
    f.serve(mediaUrl(3));
    f.queue.add(mediaUrl(1));
    f.queue.add(mediaUrl(2));
    f.queue.add(mediaUrl(3));
    CHECK(f.queue.running().size() == 2);
    CHECK(f.queue.pendingCount() == 1);
    for (int i = 0; i < 6; ++i)
    {
        f.transport.poll();
        f.queue.poll();
    }
    auto list = f.queue.running();
    REQUIRE(list.size() == 2);
    CHECK(list[0].url == mediaUrl(1));
    CHECK(list[1].url == mediaUrl(2));
    CHECK(list[1].progress.total == 12);
    f.runUntilIdle();
    CHECK(f.queue.running().empty());
}

TEST_CASE("max_parallel 0 is treated as 1")
{
    Fixture f(0);
    f.serve(mediaUrl(0));
    f.queue.add(mediaUrl(0));

    CHECK(f.queue.runningCount() == 1);
    f.runUntilIdle();
    CHECK(f.results.size() == 1);
}

TEST_CASE("a URL that is waiting or running is not added twice")
{
    Fixture f(1);
    f.serve(mediaUrl(0));
    f.serve(mediaUrl(1));

    f.queue.add(mediaUrl(0));
    f.queue.add(mediaUrl(1));
    f.queue.add(mediaUrl(0)); // running
    f.queue.add(mediaUrl(1)); // waiting

    CHECK(f.queue.pendingCount() == 1);
    f.runUntilIdle();
    CHECK(f.finishedUrls() == std::vector<std::string>{mediaUrl(0), mediaUrl(1)});
}

TEST_CASE("a finished URL can be added again")
{
    Fixture f;
    f.serve(mediaUrl(0));

    f.queue.add(mediaUrl(0));
    f.runUntilIdle();
    f.queue.add(mediaUrl(0));
    f.runUntilIdle();

    REQUIRE(f.results.size() == 2);
    CHECK(f.results[1].status == DownloadStatus::NotModified);
}

TEST_CASE("a failed job does not stop the others")
{
    Fixture f(1);
    f.serve(mediaUrl(0));
    f.serve(mediaUrl(2));

    f.queue.add(mediaUrl(0));
    f.queue.add(mediaUrl(1)); // not registered: 404
    f.queue.add(mediaUrl(2));
    f.runUntilIdle();

    REQUIRE(f.results.size() == 3);
    CHECK(f.results[0].status == DownloadStatus::Downloaded);
    CHECK(f.results[1].status == DownloadStatus::Failed);
    CHECK(f.results[2].status == DownloadStatus::Downloaded);
}

TEST_CASE("clear() cancels everything without callbacks")
{
    Fixture f(2);
    for (int i = 0; i < 5; ++i)
    {
        f.serve(mediaUrl(i));
        f.queue.add(mediaUrl(i));
    }
    f.transport.poll();

    f.queue.clear();
    f.runUntilIdle();
    for (int i = 0; i < 20; ++i)
        f.transport.poll();

    CHECK(f.results.empty());
    CHECK(f.queue.isIdle());
    CHECK(f.transport.activeCount() == 0);
}

TEST_CASE("after clear() a cancelled URL can be added again")
{
    Fixture f(1);
    f.serve(mediaUrl(0));
    f.queue.add(mediaUrl(0));
    f.transport.poll();

    f.queue.clear();
    f.queue.add(mediaUrl(0));
    f.runUntilIdle();

    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].status == DownloadStatus::Downloaded);
}

TEST_CASE("poll() drives the downloaders: a refused request is reported from there")
{
    Fixture f(1);
    f.transport.refuse_start = true;
    f.queue.add(mediaUrl(0));
    CHECK(f.results.empty()); // never from inside add()

    f.queue.poll();

    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].status == DownloadStatus::Failed);
    CHECK(f.queue.isIdle());
}

TEST_CASE("setUserAgent() applies to all downloaders")
{
    Fixture f(2);
    f.queue.setUserAgent("garlic/2.0");
    f.serve(mediaUrl(0));
    f.serve(mediaUrl(1));
    f.queue.add(mediaUrl(0));
    f.queue.add(mediaUrl(1));
    f.runUntilIdle();

    REQUIRE(f.transport.requests.size() == 4);
    for (const auto &request : f.transport.requests)
        CHECK(request.headers.find("User-Agent") == "garlic/2.0");
}

TEST_CASE("jobs can be added from inside the callback")
{
    FakeClock                clock;
    MemoryFileSystem         fs{clock};
    MemoryInventory          inventory;
    FakeHttpTransport        transport;
    std::vector<std::string> finished;

    for (int i = 0; i < 2; ++i)
    {
        FakeHttpTransport::Response r;
        r.headers.add("Content-Type", "image/jpeg");
        r.body = "data";
        transport.respond(HttpMethod::Head, mediaUrl(i), r);
        transport.respond(HttpMethod::Get, mediaUrl(i), r);
    }

    std::unique_ptr<DownloadQueue> queue;
    queue = std::make_unique<DownloadQueue>(transport, fs, inventory, clock, Fixture::config(), 1,
                                            [&](const DownloadResult &r)
                                            {
                                                finished.push_back(r.url);
                                                if (r.url == mediaUrl(0)) // e.g. the index lists new media
                                                    queue->add(mediaUrl(1));
                                            });

    queue->add(mediaUrl(0));
    for (int i = 0; i < 100 && !queue->isIdle(); ++i)
        transport.poll();

    CHECK(finished == std::vector<std::string>{mediaUrl(0), mediaUrl(1)});
}

TEST_CASE("the index does not wait for the media")
{
    const std::string index_url = "http://example.com/index.smil";
    Fixture           f(2);
    for (int i = 0; i < 4; ++i)
    {
        f.serve(mediaUrl(i), std::string(100, 'x'));
        f.queue.add(mediaUrl(i));
    }
    f.serve(index_url);
    f.queue.addIndex(index_url, "index.smil");
    f.queue.addIndex(index_url, "index.smil"); // running

    CHECK(f.queue.runningCount() == 3);
    CHECK(f.queue.pendingCount() == 2);
    CHECK(f.queue.count([&](std::string_view url) { return url == index_url; }) == 1);

    f.runUntilIdle();
    CHECK(f.finishedUrls() == std::vector<std::string>{index_url, mediaUrl(0), mediaUrl(1), mediaUrl(2), mediaUrl(3)});
}

TEST_CASE("the place of the index is not for media, a second index waits for the first")
{
    const std::string first = "http://example.com/a.smil", second = "http://example.com/b.smil";
    Fixture           f(1);
    f.serve(first);
    f.serve(second);
    f.serve(mediaUrl(0));
    f.serve(mediaUrl(1));
    f.queue.add(mediaUrl(0));
    f.queue.add(mediaUrl(1));
    CHECK(f.queue.runningCount() == 1);

    f.queue.addIndex(first, "index.smil");
    f.queue.addIndex(second, "index.smil");
    f.queue.addIndex(second, "index.smil"); // waiting
    CHECK(f.queue.runningCount() == 2);
    CHECK(f.queue.pendingCount() == 2);
    CHECK(f.queue.count([&](std::string_view url) { return url == second; }) == 1);

    SUBCASE("all of them finish")
    {
        f.runUntilIdle();
        CHECK(f.results.size() == 4);
    }
    SUBCASE("clear() drops the waiting index, too")
    {
        f.queue.clear();
        CHECK(f.queue.isIdle());
        f.runUntilIdle();
        CHECK(f.results.empty());
    }
}
