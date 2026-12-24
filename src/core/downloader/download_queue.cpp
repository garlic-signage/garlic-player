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
#include "downloader/download_queue.hpp"

#include <algorithm>

namespace garlic::core::downloader
{
    DownloadQueue::DownloadQueue(HttpTransport &transport, common::FileSystem &fs, Inventory &inventory,
                                 const common::Clock &clock, const DownloaderConfig &config, std::size_t max_parallel,
                                 Downloader::FinishedCallback callback)
        : on_finished(std::move(callback))
    {
        slots.resize(std::max<std::size_t>(max_parallel, 1) + 1); // and the one for the index
        for (Slot &slot : slots)
            slot.downloader = std::make_unique<Downloader>(transport, fs, inventory, clock, config);
    }

    void DownloadQueue::add(std::string url, std::string file_name)
    {
        if (contains(url))
            return;

        pending.push_back({std::move(url), std::move(file_name)});
        startPending();
    }

    void DownloadQueue::addIndex(std::string url, std::string file_name)
    {
        if (contains(url))
            return;

        pending_index.push_back({std::move(url), std::move(file_name)});
        startPending();
    }

    void DownloadQueue::clear()
    {
        pending.clear();
        pending_index.clear();
        for (Slot &slot : slots)
        {
            slot.downloader->cancel();
            slot.url.clear();
        }
    }

    void DownloadQueue::poll()
    {
        for (Slot &slot : slots)
            slot.downloader->poll();
    }

    void DownloadQueue::setUserAgent(const std::string &user_agent)
    {
        for (Slot &slot : slots)
            slot.downloader->setUserAgent(user_agent);
    }

    std::size_t DownloadQueue::runningCount() const noexcept
    {
        return static_cast<std::size_t>(
            std::ranges::count_if(slots, [](const Slot &slot) { return slot.downloader->isBusy(); }));
    }

    std::size_t DownloadQueue::count(const UrlFilter &filter) const
    {
        std::size_t n = 0;
        for (const auto *jobs : {&pending_index, &pending})
            for (const Job &job : *jobs)
                n += filter(job.url) ? 1 : 0;
        for (const Slot &slot : slots)
            n += slot.downloader->isBusy() && filter(slot.url) ? 1 : 0;
        return n;
    }

    std::vector<DownloadQueue::Running> DownloadQueue::running() const
    {
        std::vector<const Slot *> busy;
        for (const Slot &slot : slots)
            if (slot.downloader->isBusy())
                busy.push_back(&slot);
        std::ranges::sort(busy, {}, &Slot::started);
        std::vector<Running> list;
        for (const Slot *slot : busy)
            list.push_back({slot->url, slot->downloader->progress()});
        return list;
    }

    Downloader::Progress DownloadQueue::firstProgress(const UrlFilter &filter) const
    {
        const Slot *first = nullptr;
        for (const Slot &slot : slots)
            if (slot.downloader->isBusy() && (!filter || filter(slot.url)) &&
                (first == nullptr || slot.started < first->started))
                first = &slot;
        return first != nullptr ? first->downloader->progress() : Downloader::Progress{};
    }

    void DownloadQueue::startPending()
    {
        std::size_t index_slot = slots.size() - 1;
        start(index_slot, pending_index);
        for (std::size_t i = 0; i < index_slot; ++i)
            start(i, pending);
    }

    /// The next job, if there is one and the slot is free
    void DownloadQueue::start(std::size_t i, std::deque<Job> &jobs)
    {
        Slot &slot = slots[i];
        if (jobs.empty() || slot.downloader->isBusy())
            return;

        Job job = std::move(jobs.front());
        jobs.pop_front();
        slot.url     = job.url;
        slot.started = ++starts;

        // slots never reallocate after construction, so the index stays valid
        slot.downloader->start(std::move(job.url), std::move(job.file_name),
                               [this, i](const DownloadResult &result)
                               {
                                   slots[i].url.clear();
                                   if (on_finished)
                                       on_finished(result);
                                   startPending();
                               });
    }

    bool DownloadQueue::contains(std::string_view url) const
    {
        auto is_url = [url](const Job &job) { return job.url == url; };
        return std::ranges::any_of(pending, is_url) || std::ranges::any_of(pending_index, is_url) ||
               std::ranges::any_of(slots, [url](const Slot &slot) { return slot.url == url; });
    }
}
