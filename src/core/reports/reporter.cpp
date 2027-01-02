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
#include "reports/reporter.hpp"

#include "reports/report_xml.hpp"

#include "common/version.hpp"

#include <algorithm>

namespace garlic::core::reports
{
    /// One subscription: its schedule and its running upload.
    struct Reporter::Job final : downloader::HttpResponseHandler
    {
        Reporter          &owner;
        Kind               kind;
        smil::Subscription subscription;
        std::optional<std::chrono::steady_clock::time_point> due;
        std::optional<downloader::RequestId>                 request;
        int                                                  status = 0;
        std::string                                          sending; // log file of the running upload

        Job(Reporter &r, Kind k, smil::Subscription s) : owner(r), kind(k), subscription(std::move(s)) {}

        void onHead(const downloader::HttpResponseHead &head) override { status = head.status; }
        bool onData(std::span<const std::byte>) override { return true; }
        void onComplete(std::expected<void, downloader::TransportError> result) override
        {
            request.reset();
            owner.finished(*this, result.has_value() && status >= 200 && status < 300);
        }
    };

    namespace
    {
        std::optional<int> kindOf(std::string_view type)
        {
            if (type == "PlaylogCollection")
                return 0;
            if (type == "EventlogCollection")
                return 1;
            if (type == "InventoryReport")
                return 2;
            if (type == "SystemReport")
                return 3;
            if (type == "TaskExecutionReport")
                return 4;
            return std::nullopt; // e.g. TaskSchedule: not a report
        }

        bool same(const smil::Subscription &a, const smil::Subscription &b)
        {
            return a.type == b.type && a.action == b.action && a.method == b.method &&
                   a.refresh_interval == b.refresh_interval && a.retry_interval == b.retry_interval;
        }

        /// garlic-lib: CreateInventoryReport::getObjectId - the file name up to the first dot.
        std::string objectId(std::string_view file_name)
        {
            return std::string(file_name.substr(0, file_name.find('.')));
        }

        /// Replaces the <task> element of the same id or appends it; the lines are written by Logger::taskState.
        void addTaskStates(std::string_view lines, std::vector<std::pair<std::string, std::string>> &tasks)
        {
            static constexpr std::string_view open = "<task id=\"", close = "</task>";
            for (std::size_t start = lines.find(open); start != std::string_view::npos; start = lines.find(open, start))
            {
                std::size_t id_end = lines.find('"', start + open.size());
                std::size_t end    = lines.find(close, start);
                if (id_end == std::string_view::npos || end == std::string_view::npos)
                    return;
                std::string id(lines.substr(start + open.size(), id_end - start - open.size()));
                std::string element(lines.substr(start, end + close.size() - start));
                auto        same_id = std::ranges::find(tasks, id, &std::pair<std::string, std::string>::first);
                if (same_id != tasks.end())
                    same_id->second = std::move(element);
                else
                    tasks.emplace_back(std::move(id), std::move(element));
                start = end + close.size();
            }
        }
    }

    Reporter::Reporter(downloader::HttpTransport &t, common::FileSystem &f, const common::Clock &c, logger::Logger &log,
                       configuration::Configuration &cfg, const database::InventoryTable &inv, std::string cache,
                       SystemInfoSource info)
        : transport(t), fs(f), clock(c), logger(log), config(cfg), inventory(inv), cache_dir(std::move(cache)),
          system_info(std::move(info)), system_not_before(c.monotonic() + first_system_report)
    {
    }

    Reporter::~Reporter()
    {
        for (auto &job : jobs)
            if (job->request)
                transport.cancel(*job->request);
    }

    void Reporter::subscribe(const std::vector<smil::Subscription> &subscriptions)
    {
        std::vector<std::unique_ptr<Job>> next;
        for (const smil::Subscription &subscription : subscriptions)
        {
            auto kind = kindOf(subscription.type);
            if (!kind)
                continue;
            std::erase_if(next, [&](const auto &job) { return job->subscription.type == subscription.type; });

            auto existing = std::ranges::find_if(jobs, [&](const auto &job) { return job && same(job->subscription, subscription); });
            if (existing != jobs.end())
            {
                next.push_back(std::move(*existing)); // unchanged: keeps its schedule
                continue;
            }
            auto job = std::make_unique<Job>(*this, static_cast<Kind>(*kind), subscription);
            job->due = clock.monotonic(); // new or changed: at once
            if (job->kind == Kind::System)
                job->due = std::max(*job->due, system_not_before);
            next.push_back(std::move(job));
        }
        for (auto &job : jobs)
            if (job && job->request)
                transport.cancel(*job->request);
        jobs = std::move(next);
    }

    void Reporter::poll()
    {
        auto now = clock.monotonic();
        for (auto &job : jobs)
            if (!job->request && job->due && *job->due <= now)
                send(*job);
    }

    std::optional<std::chrono::steady_clock::time_point> Reporter::nextDeadline() const
    {
        std::optional<std::chrono::steady_clock::time_point> next;
        for (const auto &job : jobs)
            if (!job->request && job->due && (!next || *job->due < *next))
                next = job->due;
        return next;
    }

    bool Reporter::isBusy() const
    {
        return std::ranges::any_of(jobs, [](const auto &job) { return job->request.has_value(); });
    }

    // ------------------------------------------------------------------ uploads

    /// Every way out sets the next due (schedule, retry, finished); while the upload runs, request blocks it.
    void Reporter::send(Job &job)
    {
        std::string log; // the content of the log file to upload
        if (job.kind == Kind::PlayLog || job.kind == Kind::EventLog)
        {
            job.sending = nextLogFile(job.kind);
            if (job.sending.empty())
            {
                schedule(job, job.subscription.refresh_interval); // nothing to send
                return;
            }
            // read before the upload: an empty report would be sent and the log deleted after it
            auto text = fs.readFile(job.sending);
            if (!text)
            {
                logger.warning("Reporting", job.sending + " cannot be read: " + text.error().message);
                retry(job);
                return;
            }
            log = std::move(*text);
        }

        downloader::HttpRequest request{downloader::HttpMethod::Put, url(job), {}, body(job, log)};
        request.headers.add("Content-Type", "application/xml");
        request.headers.add("User-Agent", config.userAgent());

        job.status = 0;
        auto started = transport.start(request, job);
        if (!started)
        {
            logger.warning("Reporting", "upload not started: " + started.error().message);
            finished(job, false);
            return;
        }
        job.request = *started;
    }

    /// garlic-lib: doSucceed / doFailed
    void Reporter::finished(Job &job, bool ok)
    {
        bool is_log = job.kind == Kind::PlayLog || job.kind == Kind::EventLog;
        if (!ok)
        {
            logger.warning("Reporting", "upload failed: " + job.subscription.action);
            retry(job);
            return;
        }
        if (is_log)
        {
            (void)fs.remove(job.sending); // the next send() names the next file
            job.due = clock.monotonic(); // the next file at once
            return;
        }
        schedule(job, job.subscription.refresh_interval);
    }

    /// After a failure: retryInterval, without it refreshInterval.
    void Reporter::retry(Job &job)
    {
        schedule(job, job.subscription.retry_interval > 0 ? job.subscription.retry_interval
                                                          : job.subscription.refresh_interval);
    }

    void Reporter::schedule(Job &job, int seconds)
    {
        if (seconds > 0)
            job.due = clock.monotonic() + std::chrono::seconds(seconds);
        else
            job.due.reset(); // without an interval only once (garlic-lib: a timer of 0 fired all the time)
    }

    /**
     * The next log file to upload, renamed to "<log>.sending": first one left from a failed try, otherwise the oldest
     * rotated one. The current log is rotated first, so it is sent too (garlic-lib: checkForRotate).
     */
    std::string Reporter::nextLogFile(Kind kind)
    {
        auto        log     = kind == Kind::PlayLog ? logger::LogFile::Play : logger::LogFile::Event;
        std::string base    = logger.path(log);
        std::string sending = base + ".sending";
        if (fs.exists(sending))
            return sending;

        if (fs.exists(base))
            logger.rotate(log);
        int oldest = 0;
        while (fs.exists(base + "." + std::to_string(oldest + 1)))
            ++oldest;
        if (oldest == 0)
            return {};
        if (!fs.rename(base + "." + std::to_string(oldest), sending))
            return {};
        return sending;
    }

    std::string Reporter::body(const Job &job, const std::string &log)
    {
        auto now = clock.now();
        switch (job.kind)
        {
            case Kind::PlayLog:
                return playLogReport(config.uuid(), now, log);
            case Kind::EventLog:
                return eventLogReport(config.uuid(), now, log);
            case Kind::Inventory:
            {
                std::vector<InventoryObject> objects;
                for (const database::InventoryRow &row : inventory.findAll())
                {
                    bool        complete = row.state == downloader::InventoryState::Complete;
                    std::string file     = cache_dir + "/" + row.file_name + (complete ? "" : ".part");
                    objects.push_back({objectId(row.file_name), row.url, complete ? "COMPLETE" : "TRANSFER",
                                       row.content_type, row.content_length, row.last_update,
                                       fs.fileSize(file).value_or(0)});
                }
                return inventoryReport(config.uuid(), now, objects);
            }
            case Kind::TaskExecution:
                return taskExecutionReport(config.uuid(), now, taskStates());
            case Kind::System:
            {
                PlayerInfo player;
                player.uuid         = config.uuid();
                player.app_name     = "garlic-player";
                player.os           = std::string(configuration::Configuration::os());
                player.version      = std::string(common::version());
                player.player_name  = config.playerName();
                player.index_uri    = config.indexUri();
                player.reboot_days  = config.rebootDays();
                player.reboot_time  = config.rebootTime();
                player.rotation     = config.value("display/rotation");
                player.volume       = config.value("audio/volume");
                player.brightness   = config.value("display/brightness");
                player.standby_mode = config.standbyMode();
                player.max_videos   = config.value("video/max_videos");
                return systemReport(now, system_info ? system_info() : SystemInfo{}, player);
            }
        }
        return {};
    }

    /// The last state of every task: the rotated task logs, oldest first, then the current one.
    std::string Reporter::taskStates()
    {
        std::string base   = logger.path(logger::LogFile::TaskExecution);
        int         oldest = 0;
        while (fs.exists(base + "." + std::to_string(oldest + 1)))
            ++oldest;

        std::vector<std::pair<std::string, std::string>> tasks;
        for (int n = oldest; n >= 1; --n)
            addTaskStates(fs.readFile(base + "." + std::to_string(n)).value_or(""), tasks);
        addTaskStates(fs.readFile(base).value_or(""), tasks);

        std::string text;
        for (const auto &task : tasks)
            text += task.second;
        return text;
    }

    /// Logs get a new name per upload (garlic-lib: random UUID start + player UUID end), reports overwrite.
    std::string Reporter::url(const Job &job) const
    {
        if (job.kind != Kind::PlayLog && job.kind != Kind::EventLog)
            return job.subscription.action;
        std::string uuid = config.uuid();
        std::string name = configuration::Configuration::createUuid().substr(0, 23) + (uuid.size() > 23 ? uuid.substr(23) : "");
        return job.subscription.action + (job.kind == Kind::PlayLog ? "/playlog-" : "/event-") + name + ".xml";
    }
}
