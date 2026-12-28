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
#include "smil/engine.hpp"

#include "common/time_format.hpp"
#include "smil/wallclock.hpp"

#include <algorithm>
#include <utility>

namespace garlic::core::smil
{
    using std::chrono::milliseconds;
    using std::chrono::steady_clock;

    Engine::Engine(const Document &doc, const common::Clock &c, MediaSource &media, logger::Logger &log,
                   EngineConfig cfg)
        : document(doc), clock(c), media_source(media), logger(log), config(std::move(cfg)), random(config.random_seed)
    {
        Runtime body;
        body.container = &document.body;
        nodes.push_back(body);
        for (const Node &child : document.body.children)
            addNode(child, 0);
        for (std::size_t i = 0; i < nodes.size(); ++i)
            registerListeners(i);
    }

    /// One Runtime per node of the tree, in the order of the tree; children know their parent.
    void Engine::addNode(const Node &node, std::size_t parent)
    {
        std::size_t index = nodes.size();
        nodes.emplace_back();
        nodes[index].parent = parent;
        nodes[parent].children.push_back(index);

        if (const auto *media = std::get_if<Media>(&node))
            nodes[index].media = media;
        else
        {
            const auto &container  = std::get<Container>(node);
            nodes[index].container = &container;
            for (const Node &child : container.children)
                addNode(child, index);
        }
    }

    // ------------------------------------------------------------------ interface for the player

    void Engine::start()
    {
        clock_snapshot = std::pair{clock.monotonic(), clock.now()};
        document_day   = std::chrono::floor<std::chrono::days>(common::toLocalTime(clock_snapshot->second));
        activate(0);
        clock_snapshot.reset();
    }

    void Engine::stop()
    {
        cut = Cut{0, Fill::Remove, false}; // nothing stays, whatever fill says
        stopChildren(0);
        cut.reset();
        releaseStills([](const Still &) { return true; });
        Runtime &body = nodes[0];
        body.state    = State::Ended;
        ++body.activation;
        ++body.generation;
        schedule.clear(); // the frozen events went with stopChildren(): every paused element is stopped
    }

    std::vector<Command> Engine::poll()
    {
        clock_snapshot = std::pair{clock.monotonic(), clock.now()};
        auto now       = clock_snapshot->first;
        while (!schedule.empty() && schedule.front().time <= now)
        {
            Scheduled event = pop();
            event_time      = now - event.time <= config.catch_up_limit ? event.time : now;
            Runtime &n         = nodes[event.node];
            bool     per_activation = event.type == EventType::Begin || event.type == EventType::End;
            if (event.generation != (per_activation ? n.activation : n.generation))
                continue; // belongs to an interval or activation that is over

            switch (event.type)
            {
                case EventType::SimpleEnd:
                    if (n.media)
                        mediaSimpleEnd(event.node);
                    else
                    {
                        cutChildren(event.node, mayRepeat(event.node)); // the dur of the container cuts its children
                        containerSimpleEnd(event.node);
                    }
                    break;
                case EventType::Skipped:
                    intervalEnded(event.node);
                    break;
                case EventType::End:
                    --n.pending_ends;
                    if (event.wallclock != no_wallclock)
                        scheduleWallclock(event.node, event.wallclock, true, event.occurrence, event.time); // the next one
                    endEvent(event.node);
                    break;
                case EventType::Begin:
                    --n.pending_begins;
                    if (event.wallclock != no_wallclock)
                        scheduleWallclock(event.node, event.wallclock, false, event.occurrence, event.time); // the next one
                    tryStart(event.node, event.elapsed);
                    settle(event.node);
                    break;
                case EventType::FadeOut:
                    if (!mayRepeat(event.node) && !n.interrupted) // only at the end of the last pass
                        pending.emplace_back(FadeOutMedia{n.instance});
                    break;
            }
        }
        event_time.reset();
        clock_snapshot.reset();
        for (InstanceId id : released) // after the starts: the player still has the old picture when the new one comes
            pending.emplace_back(StopMedia{id});
        released.clear();
        return std::exchange(pending, {});
    }

    std::optional<steady_clock::time_point> Engine::nextDeadline() const
    {
        if (!pending.empty() || !released.empty())
            return clock.monotonic();
        if (schedule.empty())
            return std::nullopt;
        return schedule.front().time;
    }

    void Engine::mediaFinished(InstanceId id)
    {
        if (auto node = findInstance(id))
            earlyEnd(*node);
    }

    void Engine::mediaTimeLeft(InstanceId id, milliseconds left)
    {
        auto node = findInstance(id);
        if (!node || nodes[*node].interrupted || hasDur(nodes[*node].media->timing) || left <= milliseconds(0))
            return;
        nodes[*node].length = left;
        for (std::size_t n = *node; n != 0; n = nodes[n].parent)
            if (nodes[n].paused) // its events are frozen; the fade comes after the end then
                return;
        planFadeOut(*node, left);
    }

    void Engine::mediaFailed(InstanceId id, MediaError error, std::string_view reason)
    {
        if (auto node = findInstance(id); node && !nodes[*node].interrupted)
        {
            const Media *media = nodes[*node].media;
            std::string_view name = error == MediaError::NotAvailable ? "MEDIA_NOT_AVAILABLE"
                                    : error == MediaError::Playback   ? "MEDIA_PLAYBACK_ERROR"
                                                                      : "MEDIA_OPEN_ERROR";
            auto now = clock.monotonic();
            if (media)
            {
                auto [last, added] = failed_media.try_emplace(std::string(name) + " " + media->src, now);
                if (added || now - last->second >= failed_media_interval)
                {
                    last->second = now;
                    logger.event(logger::Severity::Error, "MediaPlayer", name,
                                 {{"contentId", media->log_content_id}, {"resourceURI", media->src},
                                  {"errorMessage", std::string(reason)}});
                }
            }
            nodes[*node].failed = true;
            earlyEnd(*node);
        }
    }

    void Engine::accessKey(char key)
    {
        if (key >= 'A' && key <= 'Z')
            key = static_cast<char>(key - 'A' + 'a');
        if (auto it = by_accesskey.find(key); it != by_accesskey.end())
            for (const Listener &listener : it->second)
                deliver(listener);
    }

    void Engine::notify(std::string_view name)
    {
        if (auto it = by_notify.find(name); it != by_notify.end())
            for (const Listener &listener : it->second)
                deliver(listener);
    }

    void Engine::elementActivated(InstanceId id)
    {
        if (auto node = findInstance(id))
            fire(*node, Listener::Symbol::Activate);
    }

    std::optional<steady_clock::time_point> Engine::plannedEnd(InstanceId id) const
    {
        auto node = findInstance(id);
        if (!node)
            return std::nullopt;
        const Runtime                          &n = nodes[*node];
        std::optional<steady_clock::time_point> earliest;
        for (const Scheduled &event : schedule)
        {
            bool valid = (event.type == EventType::SimpleEnd && event.generation == n.generation) ||
                         (event.type == EventType::End && event.generation == n.activation);
            if (event.node == *node && valid && (!earliest || event.time < *earliest))
                earliest = event.time;
        }
        return earliest;
    }

    // ------------------------------------------------------------------ helpers

    steady_clock::time_point Engine::timeBase() const
    {
        return event_time.value_or(clock.monotonic());
    }

    void Engine::at(steady_clock::time_point time, std::size_t node, EventType type, std::size_t wallclock,
                    milliseconds elapsed)
    {
        bool per_activation = type == EventType::Begin || type == EventType::End;
        push(Scheduled{time, next_order++, node, per_activation ? nodes[node].activation : nodes[node].generation,
                       type, wallclock, elapsed});
    }

    void Engine::push(Scheduled event)
    {
        schedule.push_back(event);
        std::push_heap(schedule.begin(), schedule.end(), std::greater<>{});
    }

    Engine::Scheduled Engine::pop()
    {
        std::pop_heap(schedule.begin(), schedule.end(), std::greater<>{});
        Scheduled event = schedule.back();
        schedule.pop_back();
        return event;
    }

    const std::string &Engine::idOf(std::size_t node) const
    {
        return nodes[node].media ? nodes[node].media->id : nodes[node].container->id;
    }

    const Timing &Engine::timingOf(std::size_t node) const
    {
        return nodes[node].media ? nodes[node].media->timing : nodes[node].container->timing;
    }

    std::optional<std::size_t> Engine::findInstance(InstanceId id) const
    {
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].media && nodes[i].instance == id && nodes[i].state == State::Active)
                return i;
        return std::nullopt;
    }

    /**
     * All regions whose regionName (or id, if it has no regionName) is the region of the medium, like the
     * RegionsList of the old player. Unknown region: the first region, i.e. the lowest z-index.
     */
    std::vector<std::size_t> Engine::regionsOf(const Media &media) const
    {
        std::vector<std::size_t> found;
        const auto              &regions = document.head.regions;
        for (std::size_t i = 0; i < regions.size(); ++i)
        {
            const std::string &name = regions[i].region_name.empty() ? regions[i].id : regions[i].region_name;
            if (name == media.region)
                found.push_back(i);
        }
        if (found.empty())
            found.push_back(0);
        return found;
    }

    bool Engine::hasDur(const Timing &timing) const
    {
        return (timing.dur.type == Duration::Type::Clock && timing.dur.value.count() > 0) ||
               timing.dur.type == Duration::Type::Indefinite;
    }

    bool Engine::isEmpty(std::size_t container) const
    {
        const Runtime &c = nodes[container];
        if (c.container->kind == ContainerKind::Excl) // its children are priorityClasses
            return std::ranges::all_of(c.children, [&](std::size_t pc) { return nodes[pc].children.empty(); });
        return c.children.empty();
    }

    // ------------------------------------------------------------------ triggers

    /**
     * Registers the triggers an element waits for, garlic-lib: ElementsContainer::distributeTriggers. Every listener
     * reacts, also several on the same key (garlic-lib: only the last one per key and notify name).
     */
    void Engine::registerListeners(std::size_t node)
    {
        auto add = [&](const TimeCondition &condition, bool is_end)
        {
            if (const auto *sync = std::get_if<SyncBase>(&condition))
            {
                auto symbol = sync->edge == SyncBase::Edge::Begin ? Listener::Symbol::Begin : Listener::Symbol::End;
                by_source[sync->id].push_back({node, is_end, symbol, sync->offset});
            }
            else if (const auto *event = std::get_if<Event>(&condition))
            {
                auto symbol = event->type == Event::Type::BeginEvent ? Listener::Symbol::Begin
                              : event->type == Event::Type::EndEvent ? Listener::Symbol::End
                                                                     : Listener::Symbol::Activate;
                by_source[event->id].push_back({node, is_end, symbol, event->offset});
            }
            else if (const auto *key = std::get_if<AccessKey>(&condition))
                by_accesskey[key->key].push_back({node, is_end, Listener::Symbol::Begin, key->offset});
            else if (const auto *notification = std::get_if<Notify>(&condition))
                by_notify[notification->name].push_back({node, is_end, Listener::Symbol::Begin, notification->offset});
        };
        const Timing &timing = timingOf(node);
        for (const TimeCondition &condition : timing.begin)
            add(condition, false);
        for (const TimeCondition &condition : timing.end)
            add(condition, true);
    }

    /// The element has begun, ended or was activated: its listeners get a begin or end time.
    void Engine::fire(std::size_t node, Listener::Symbol symbol)
    {
        auto it = by_source.find(idOf(node));
        if (it == by_source.end())
            return;
        for (const Listener &listener : it->second)
            if (listener.symbol == symbol)
                deliver(listener);
    }

    /**
     * A trigger reaches its listener: a begin or end time at now + offset, handled like every other one (restart,
     * excl, expr). Only for elements that are activated in a playing parent (garlic-lib: "only active elements!").
     * A negative offset means "began that long ago": it starts now for the rest of its dur, if there is one.
     */
    void Engine::deliver(const Listener &listener)
    {
        Runtime &n = nodes[listener.node];
        if (n.state != State::Waiting && n.state != State::Active)
            return;
        if (listener.node != 0 && nodes[n.parent].state != State::Active)
            return;

        auto now = timeBase();
        if (listener.is_end)
        {
            at(now + std::max(listener.offset, milliseconds(0)), listener.node, EventType::End);
            ++n.pending_ends;
        }
        else if (listener.offset >= milliseconds(0))
        {
            at(now + listener.offset, listener.node, EventType::Begin);
            ++n.pending_begins;
        }
        else
        {
            const Duration &dur   = timingOf(listener.node).dur;
            milliseconds    begun = -listener.offset;
            if (dur.type == Duration::Type::Indefinite || dur.type == Duration::Type::Media ||
                (dur.type == Duration::Type::Clock && dur.value > begun))
            {
                at(now, listener.node, EventType::Begin, no_wallclock, begun);
                ++n.pending_begins;
            }
        }
    }

    /// Begin triggers of an element fire once per interval (not for repeatCount: no new begin in the standard).
    void Engine::announceBegin(std::size_t node)
    {
        if (nodes[node].announced)
            return;
        nodes[node].announced = true;
        fire(node, Listener::Symbol::Begin);
    }

    /// End triggers fire at every end of an interval, also when it is cut or displaced (garlic-lib: stopSimpleTimers).
    void Engine::announceEnd(std::size_t node)
    {
        if (!nodes[node].announced)
            return;
        nodes[node].announced = false;
        fire(node, Listener::Symbol::End);
    }

    /**
     * Plans the next occurrence of a wallclock in the begin (or end) list, after the one that just fired (after):
     * if the event came a little early compared to the system time, the same occurrence must not come twice.
     * False if there is none any more.
     */
    bool Engine::scheduleWallclock(std::size_t node, std::size_t index, bool is_end, std::chrono::local_seconds after,
                                   std::optional<steady_clock::time_point> planned)
    {
        const Timing &timing    = timingOf(node);
        Wallclock     wallclock = resolved(std::get<Wallclock>((is_end ? timing.end : timing.begin)[index]));
        auto [monotonic_now, system_now] = clockNow();
        auto local_now = common::toLocalTime(system_now); // whole seconds
        auto next      = wallclockTriggers(wallclock, std::max(local_now, after)).next;
        if (!next)
            return false;
        // the fraction of the current second, cut off by local_seconds: without it a wallclock came up to 1 s late
        auto fraction = system_now - std::chrono::floor<std::chrono::seconds>(system_now);
        auto due      = monotonic_now + (*next - local_now) - fraction;
        // the next occurrence after one that fired counts from the time that one was planned for: two wallclocks with
        // the same times stay due at the same moment, so the document order decides every time. Unless the system
        // time jumped (NTP, set by hand): then the clocks decide.
        if (planned)
        {
            auto by_plan = *planned + (*next - after);
            if (std::chrono::abs(by_plan - due) <= std::chrono::seconds(1))
                due = by_plan;
        }
        push(Scheduled{due, next_order++, node, nodes[node].activation, is_end ? EventType::End : EventType::Begin,
                       index, milliseconds(0), *next});
        ++(is_end ? nodes[node].pending_ends : nodes[node].pending_begins);
        return true;
    }

    /// How long ago the wallclock fired last, if it did.
    std::optional<milliseconds> Engine::wallclockBegunAgo(const Wallclock &wallclock) const
    {
        auto system_now = clockNow().second;
        auto local_now  = common::toLocalTime(system_now); // whole seconds
        auto previous   = wallclockTriggers(resolved(wallclock), local_now).previous;
        if (!previous)
            return std::nullopt;
        auto fraction = system_now - std::chrono::floor<std::chrono::seconds>(system_now); // cut off by local_seconds
        return std::chrono::duration_cast<milliseconds>(local_now - *previous + fraction);
    }

    Wallclock Engine::resolved(const Wallclock &wallclock) const
    {
        if (!wallclock.time_only)
            return wallclock;
        Wallclock result   = wallclock;
        auto      time     = wallclock.start.time_since_epoch(); // only the time of day
        result.time_only   = false;
        if (!wallclock.zone)
            result.start = document_day + time;
        else // the time in that zone on the day of the document, in local time
            result.start = common::toLocalTime(
                std::chrono::sys_seconds{std::chrono::sys_days{document_day.time_since_epoch()} + time - *wallclock.zone});
        return result;
    }

    std::pair<steady_clock::time_point, std::chrono::system_clock::time_point> Engine::clockNow() const
    {
        if (clock_snapshot)
            return *clock_snapshot;
        return {clock.monotonic(), clock.now()};
    }

    // ------------------------------------------------------------------ lifecycle of every element

    /**
     * The parent activates the element: a par at the start of its run, a seq when the previous child has ended.
     * begin and end count from now, garlic-lib: activateTriggerTimers, BeginTimer, EndTimer.
     *
     *   begin 0s        start now
     *   begin 5s        start in 5 s
     *   begin -2s       has begun 2 s ago: start now for the rest of its dur, if there is a rest; with an end time
     *                   start now if no end came after the begin (begin 00:00, end 23:59 daily, started at noon)
     *   begin indefinite  wait for a trigger
     *   end 10s         ends in 10 s, whether it plays or still waits
     *   end 0s, -2s     has ended already: does not start
     */
    void Engine::activate(std::size_t node)
    {
        Runtime      &n      = nodes[node];
        const Timing &timing = timingOf(node);
        ++n.activation;
        ++n.generation;
        n.state          = State::Waiting;
        n.pending_begins = 0;
        n.pending_ends   = 0;
        n.open_begin     = false;
        n.open_end       = false;
        n.started_once   = false;
        n.announced      = false;
        auto now         = timeBase();

        bool                        ended_already = false;
        bool                        timed_end     = false; // an end time (offset or wallclock), not only a trigger
        std::optional<milliseconds> ended_ago;             // the latest end time in the past (wallclock)
        for (std::size_t i = 0; i < timing.end.size(); ++i)
        {
            const TimeCondition &condition = timing.end[i];
            if (const auto *offset = std::get_if<Offset>(&condition))
            {
                if (offset->value > milliseconds(0))
                {
                    at(now + offset->value, node, EventType::End);
                    ++n.pending_ends;
                    timed_end = true;
                }
                else
                    ended_already = true;
            }
            else if (const auto *wallclock = std::get_if<Wallclock>(&condition))
            {
                timed_end = true;
                if (auto ago = wallclockBegunAgo(*wallclock); ago && (!ended_ago || *ago < *ended_ago))
                    ended_ago = ago;
                scheduleWallclock(node, i, true); // only the next end: a past one ended an earlier interval
            }
            else if (!std::holds_alternative<Indefinite>(condition))
                n.open_end = true; // a trigger: the end stays open
        }

        bool                        begin_now = false;
        std::optional<milliseconds> begun_ago; // the latest begin in the past
        auto                        past      = [&](milliseconds ago)
        {
            if (ago == milliseconds(0))
                begin_now = true;
            else if (!begun_ago || ago < *begun_ago)
                begun_ago = ago;
        };
        for (std::size_t i = 0; i < timing.begin.size(); ++i)
        {
            const TimeCondition &condition = timing.begin[i];
            if (const auto *offset = std::get_if<Offset>(&condition))
            {
                if (offset->value > milliseconds(0))
                {
                    at(now + offset->value, node, EventType::Begin);
                    ++n.pending_begins;
                }
                else
                    past(-offset->value);
            }
            else if (const auto *wallclock = std::get_if<Wallclock>(&condition))
            {
                // garlic-lib: activateWallClock - the next time is planned, a past one counts like a negative begin
                if (auto ago = wallclockBegunAgo(*wallclock))
                    past(*ago);
                scheduleWallclock(node, i, false);
            }
            else
                n.open_begin = true; // indefinite or a trigger
        }

        if (ended_already)
        {
            at(now, node, EventType::End); // ends without being shown
            return;
        }
        // A start now goes through the schedule as well (same poll): so all siblings of a par are activated first
        // and none misses the begin trigger of another one (e.g. begin="video.begin").
        if (begin_now)
        {
            at(now, node, EventType::Begin);
            ++n.pending_begins;
            return;
        }
        if (begun_ago)
        {
            // still within its interval? garlic-lib: BeginTimer::mustStartImmediately
            //   with an end time: active if no end came after the begin (SMIL: the interval runs from the begin to
            //   the next end); a dur with a time must not be over either
            //   without: allowByDurTimer, only the rest of a dur
            const Duration &dur  = timing.dur;
            bool            rest = false;
            if (timed_end)
                rest = (!ended_ago || *ended_ago > *begun_ago) &&
                       (dur.type != Duration::Type::Clock || dur.value > *begun_ago);
            else
                rest = dur.type == Duration::Type::Indefinite || dur.type == Duration::Type::Media ||
                       (dur.type == Duration::Type::Clock && dur.value > *begun_ago);
            if (rest)
            {
                at(now, node, EventType::Begin, no_wallclock, *begun_ago);
                ++n.pending_begins;
                return;
            }
        }
        if (n.pending_begins == 0 && !n.open_begin && n.pending_ends == 0 && !n.open_end)
            skip(node); // can never start: skipped instead of blocking the parent
    }

    /**
     * A begin time has come, garlic-lib: prepareDurationTimers with isRestartable and Expr.
     *   restart="always"         a playing element starts a new interval (new instance)
     *   restart="whenNotActive"  a playing element ignores it
     *   restart="never"          only the first start of this activation
     * expr is checked at every start; false skips the element. In an excl the priority rules may defer or ignore it.
     */
    void Engine::tryStart(std::size_t node, milliseconds elapsed)
    {
        Runtime      &n      = nodes[node];
        const Timing &timing = timingOf(node);
        if (n.state == State::Active)
        {
            if (timing.restart != Restart::Always)
                return;
            stopNode(node); // the current interval ends, a new one begins
            n.state = State::Waiting; // an excl may defer or ignore the new one: it must not end a second time
        }
        else if (n.started_once && timing.restart == Restart::Never)
            return;

        const std::string &expr = n.media ? n.media->expr : n.container->expr;
        if (!evaluateExpr(expr, ExprContext{clock.now(), config.player_id, config.player_name}))
        {
            skip(node);
            return;
        }

        if (n.media)
            startMedia(node, elapsed);
        else
            startContainer(node, elapsed);
        if (n.state == State::Active && !n.skipping)
            n.started_once = true;
    }

    /**
     * A skipped element is not shown, but its interval ends after skip_delay like a normal one, garlic-lib:
     * skipElement. So it counts for endsync and a seq of skipped elements does not loop without time.
     */
    void Engine::skip(std::size_t node)
    {
        Runtime &n = nodes[node];
        n.state    = State::Active;
        n.skipping = true;
        n.instance = 0;
        ++n.generation;
        at(timeBase() + config.skip_delay, node, EventType::Skipped);
    }

    /**
     * A time of the end attribute. If no further end can come (no end time left, no trigger in the end list), the
     * element ends for this activation and later begins are void: there is no end for them (standard: getNextInterval
     * fails). Otherwise only the current interval ends.
     */
    void Engine::endEvent(std::size_t node)
    {
        Runtime &n = nodes[node];
        if (n.pending_ends > 0 || n.open_end)
        {
            if (n.state != State::Active)
                return; // no interval to end
            stopNode(node);
            intervalEnded(node);
            return;
        }
        if (n.state == State::Active)
            stopNode(node);
        n.state    = State::Ended;
        n.deferred = false; // a queued entry is void
        ++n.activation;
        ++n.generation;
        if (node != 0)
            childEnded(n.parent, node);
    }

    /// An interval is over (dur, end of the medium, skipped). With begin times to come the element waits for them.
    void Engine::intervalEnded(std::size_t node)
    {
        Runtime &n = nodes[node];
        if (n.container)
        {
            announceEnd(node);
            leaveStills(node);
        }
        ++n.generation;
        if (n.pending_begins > 0 || n.open_begin)
            n.state = State::Waiting;
        else
        {
            n.state = State::Ended;
            ++n.activation;
        }
        if (node != 0)
            childEnded(n.parent, node);
    }

    /// After an ignored begin (restart, excl never): if nothing will come any more, the element has ended.
    void Engine::settle(std::size_t node)
    {
        Runtime &n = nodes[node];
        if (n.state != State::Waiting || n.deferred || n.pending_begins > 0 || n.open_begin)
            return;
        n.state = State::Ended;
        ++n.activation;
        if (node != 0)
            childEnded(n.parent, node);
    }

    /// Stops the current interval without telling anybody: stop command for media, children of containers.
    void Engine::stopNode(std::size_t node)
    {
        Runtime &n = nodes[node];
        if (n.state != State::Active)
            return;
        if (!n.skipping)
        {
            if (n.media)
                endMedia(node);
            else
            {
                cutChildren(node, false);
                announceEnd(node);
                if (!cut) // otherwise the outer container decides
                    leaveStills(node);
            }
        }
        if (n.paused) // its frozen events are void
        {
            std::erase_if(frozen, [&](const auto &entry) { return entry.first == node; });
            n.paused = false;
        }
        ++n.generation;
    }

    /// repeatCount is ignored while begin times are to come, garlic-lib: !isBeginTimerActive().
    bool Engine::mayRepeat(std::size_t node) const
    {
        const Runtime &n = nodes[node];
        if (n.pending_begins > 0 && timingOf(node).restart != Restart::Never)
            return false;
        const Timing &timing = timingOf(node);
        return timing.repeat_indefinite || n.remaining_repeats > 1;
    }

    // ------------------------------------------------------------------ containers

    /**
     * Starts a container, garlic-lib: TSeq/TPar::prepareDurationTimers. Skipped if dur is 0 or "media", or if it has
     * no children and no dur - unless it has an end. An empty container with dur or end is a pause of that length.
     */
    void Engine::startContainer(std::size_t container, milliseconds elapsed)
    {
        Runtime        &c       = nodes[container];
        const Duration &dur     = c.container->timing.dur;
        bool            has_end = !c.container->timing.end.empty();
        bool            no_time = dur.type == Duration::Type::Media ||
                       (dur.type == Duration::Type::Clock && dur.value.count() <= 0);
        bool            empty   = isEmpty(container);
        if ((no_time && !has_end) || (empty && !hasDur(c.container->timing) && !has_end))
        {
            skip(container);
            return;
        }
        if (!admit(container))
            return;

        c.state             = State::Active;
        c.skipping          = false;
        c.remaining_repeats = c.container->timing.repeat_count;
        elementBegun(container);
        announceBegin(container); // garlic-lib fired begin triggers of containers only with a dur
        beginRun(container, elapsed);
    }

    /// One run of a container: seq and body activate their children one after another, par all at once.
    void Engine::beginRun(std::size_t container, milliseconds elapsed)
    {
        Runtime &c = nodes[container];
        ++c.generation; // events of the previous run do not count any more
        const Duration &dur = c.container->timing.dur;
        if (dur.type == Duration::Type::Clock)
            at(timeBase() + dur.value - elapsed, container, EventType::SimpleEnd);

        switch (c.container->kind)
        {
            case ContainerKind::Body:
            case ContainerKind::Seq:
                c.run_order  = pickChildren(container);
                c.next_child = 0;
                playNext(container);
                break;
            case ContainerKind::Par:
                for (std::size_t child : c.children) // empty: a pause, its dur or end ends it
                    activate(child);
                break;
            case ContainerKind::Excl:
                // playing and queue are empty: stopChildren() cleared them, or the last element has ended. Without
                // elements the excl is a pause: startContainer() started it only with a dur or an end.
                for (std::size_t priority_class : c.children)
                    startPriorityClass(priority_class);
                break;
            case ContainerKind::PriorityClass:
                break; // started by its excl
        }
    }

    /**
     * The children of one seq run: all in order, or with pickNumber N random ones, garlic-lib: TShuffle. The children
     * are shuffled once per engine (garlic-lib: once when parsing), then every run takes the next N of this fixed
     * order and starts again from the front at the end - deliberately the same order every round.
     * Own Fisher-Yates instead of std::shuffle, which shuffles differently on every standard library.
     */
    std::vector<std::size_t> Engine::pickChildren(std::size_t container)
    {
        Runtime &c = nodes[container];
        if (!c.container->pick_number || c.children.empty())
            return c.children;

        if (c.pick_order.empty())
        {
            c.pick_order = c.children;
            for (std::size_t n = c.pick_order.size() - 1; n > 0; --n)
                std::swap(c.pick_order[n], c.pick_order[random() % (n + 1)]);
        }

        std::vector<std::size_t> picked;
        for (int i = 0; i < *c.container->pick_number; ++i)
        {
            if (c.pick_next >= c.pick_order.size())
                c.pick_next = 0;
            picked.push_back(c.pick_order[c.pick_next++]);
        }
        return picked;
    }

    /// seq: activates the next child and waits until it has ended; after the last one the children are done.
    void Engine::playNext(std::size_t container)
    {
        Runtime &c = nodes[container];
        if (c.next_child < c.run_order.size())
            activate(c.run_order[c.next_child++]);
        else
            childrenDone(container);
    }

    /**
     * An interval of a child is over (it waits for a later begin) or the child has ended, garlic-lib: TSeq/TPar::next.
     * The seq goes on only when the child has ended; endsync first/id react to every interval, last waits for all.
     */
    void Engine::childEnded(std::size_t container, std::size_t child)
    {
        Runtime &c = nodes[container];
        if (c.state != State::Active)
            return;

        switch (c.container->kind)
        {
            case ContainerKind::Body:
            case ContainerKind::Seq:
                if (nodes[child].state == State::Ended)
                    playNext(container);
                break;
            case ContainerKind::Par:
            {
                // endsync, only if no dur decides, garlic-lib: TPar::interruptByEndSync
                const Container &par = *c.container;
                bool by_endsync      = par.endsync == EndSync::First ||
                                  (par.endsync == EndSync::Element && idOf(child) == par.endsync_id);
                if (by_endsync && !hasDur(par.timing))
                {
                    cutChildren(container, mayRepeat(container));
                    containerSimpleEnd(container);
                    return;
                }
                for (std::size_t other : c.children)
                    if (nodes[other].state != State::Ended)
                        return; // endsync last: wait for all
                childrenDone(container);
                break;
            }
            case ContainerKind::PriorityClass:
            {
                std::size_t excl = c.parent;
                Runtime    &e    = nodes[excl];
                if (e.state != State::Active)
                    return;

                // endsync of the excl reacts to the elements, garlic-lib: TExcl::next
                const Container &x = *e.container;
                bool by_endsync    = x.endsync == EndSync::First ||
                                  (x.endsync == EndSync::Element && idOf(child) == x.endsync_id);
                if (by_endsync && !hasDur(x.timing) && !interrupting)
                {
                    cutChildren(excl, mayRepeat(excl));
                    containerSimpleEnd(excl);
                    return;
                }

                if (e.playing == child)
                {
                    e.playing.reset();
                    playFromQueue(excl);
                }

                for (std::size_t other : c.children)
                    if (nodes[other].state != State::Ended)
                        return;
                c.state = State::Ended; // all elements of the class are through
                ++c.generation;
                childEnded(excl, container);
                break;
            }
            case ContainerKind::Excl:
                for (std::size_t other : c.children)
                    if (nodes[other].state != State::Ended)
                        return;
                childrenDone(container); // all classes are through, the queue is empty
                break;
        }
    }

    /**
     * All children are through: with a dur the container waits for it, otherwise its simple duration is over.
     * An empty container with end and without dur waits for the end: SMIL defines its simple duration as indefinite
     * (5.4.3 "The end attribute"), garlic-lib started it and only the end timer stopped it.
     */
    void Engine::childrenDone(std::size_t container)
    {
        const Timing &timing = nodes[container].container->timing;
        if (hasDur(timing))
            return;
        if (isEmpty(container)) // without dur it has an end, otherwise startContainer() had skipped it
            return;
        containerSimpleEnd(container);
    }

    /// Repeat (repeatCount) or end of the interval, garlic-lib: finishedSimpleDuration.
    void Engine::containerSimpleEnd(std::size_t container)
    {
        Runtime &c = nodes[container];
        if (mayRepeat(container))
        {
            if (!c.container->timing.repeat_indefinite)
                --c.remaining_repeats;
            // the simple duration is over: only "transition" bridges the time to the first medium of the next run
            releaseStills([&](const Still &still)
                          { return still.fill != Fill::Transition && contains(container, still.holder); });
            beginRun(container, milliseconds(0));
            return;
        }
        intervalEnded(container);
    }

    /// Ends everything in the container, without telling anybody: when dur, endsync, end or a restart cuts it.
    void Engine::stopChildren(std::size_t container)
    {
        for (std::size_t child : nodes[container].children)
        {
            Runtime &n = nodes[child];
            if (n.state != State::Active && n.state != State::Waiting)
                continue;
            stopNode(child);
            n.state    = State::Ended;
            n.deferred = false;
            ++n.activation; // begin and end times of the child are void
            ++n.generation;
        }
        nodes[container].playing.reset();
        nodes[container].queue.clear();
    }

    /// stopChildren() for a container that ends: the outermost one decides with its fill what stays of all of them.
    void Engine::cutChildren(std::size_t container, bool repeats)
    {
        bool outermost = !cut;
        if (outermost)
            cut = Cut{container, timingOf(container).fill, repeats};
        stopChildren(container);
        if (outermost)
            cut.reset();
    }

    // ------------------------------------------------------------------ fill

    /// The time container that limits how long a picture of the element stays: a priorityClass has no timing.
    std::size_t Engine::holderOf(std::size_t node) const
    {
        std::size_t parent = nodes[node].parent;
        return nodes[parent].container->kind == ContainerKind::PriorityClass ? nodes[parent].parent : parent;
    }

    /// Is node the container itself or somewhere in it?
    bool Engine::contains(std::size_t container, std::size_t node) const
    {
        while (node != container && node != 0)
            node = nodes[node].parent;
        return node == container;
    }

    namespace
    {
        bool hasPicture(const Media &media)
        {
            return media.kind != MediaKind::Audio && media.kind != MediaKind::Command;
        }
    }

    /**
     * A medium ends: does its last picture stay? Then it is remembered as Still.
     *   it ends by itself                 its own fill decides
     *   an ending container cuts it       the fill of the container decides, the medium's own time does not go on
     *   only a run of the container ends  only "transition" stays, until the next run shows something
     */
    bool Engine::keepPicture(std::size_t node)
    {
        const Runtime &m = nodes[node];
        if (m.failed || !hasPicture(*m.media))
            return false;

        std::size_t origin = node;
        Fill        fill   = m.media->timing.fill;
        if (cut && cut->repeats)
        {
            if (fill != Fill::Transition)
                return false;
        }
        else if (cut)
        {
            origin = cut->container;
            fill   = cut->fill;
        }
        if (fill == Fill::Remove)
            return false;
        stills.push_back({m.instance, node, origin, holderOf(origin), fill});
        return true;
    }

    template <typename Condition>
    void Engine::releaseStills(Condition condition)
    {
        std::erase_if(stills,
                      [&](const Still &still)
                      {
                          if (!condition(still))
                              return false;
                          released.push_back(still.instance);
                          return true;
                      });
    }

    /// A container has ended: with fill="remove" the pictures in it go, otherwise they stay as long as its fill says.
    void Engine::leaveStills(std::size_t container)
    {
        Fill fill = timingOf(container).fill;
        if (fill == Fill::Remove)
        {
            releaseStills([&](const Still &still) { return contains(container, still.holder); });
            return;
        }
        for (Still &still : stills)
            if (contains(container, still.holder))
            {
                still.origin = container;
                still.holder = holderOf(container);
                still.fill   = fill;
            }
    }

    /**
     * An element begins (or is resumed): in a seq or excl it ends the "freeze" of the others, everywhere the picture of
     * its own last interval. A skipped element shows nothing and does not count, so the picture bridges it.
     */
    void Engine::elementBegun(std::size_t node)
    {
        std::size_t holder        = holderOf(node);
        bool        one_at_a_time = nodes[holder].container->kind != ContainerKind::Par;
        releaseStills(
            [&](const Still &still)
            {
                return still.holder == holder && still.fill != Fill::Transition &&
                       (still.origin == node || (one_at_a_time && still.fill == Fill::Freeze));
            });
    }

    /// A medium is shown: it ends "transition" in its regions, wherever in the tree the old picture comes from.
    void Engine::regionTaken(std::size_t node)
    {
        if (!hasPicture(*nodes[node].media))
            return;
        auto regions = regionsOf(*nodes[node].media);
        releaseStills(
            [&](const Still &still)
            {
                return still.fill == Fill::Transition &&
                       std::ranges::any_of(regionsOf(*nodes[still.node].media), [&](std::size_t region)
                                           { return std::ranges::find(regions, region) != regions.end(); });
            });
    }

    // ------------------------------------------------------------------ excl

    /// A priorityClass has no timing: it activates all its elements at once and ends when all have ended.
    void Engine::startPriorityClass(std::size_t priority_class)
    {
        Runtime &pc = nodes[priority_class];
        ++pc.activation;
        ++pc.generation;
        pc.skipping = false;
        if (pc.children.empty())
        {
            pc.state = State::Ended;
            return;
        }
        pc.state = State::Active;
        for (std::size_t child : pc.children)
            activate(child);
    }

    std::size_t Engine::classIndex(std::size_t priority_class) const
    {
        const auto &classes = nodes[nodes[priority_class].parent].children;
        return static_cast<std::size_t>(std::ranges::find(classes, priority_class) - classes.begin());
    }

    /**
     * An element of an excl wants to start, garlic-lib: TExcl::determineContinue. Only one plays; the priorityClass of
     * the playing one decides with peers (same class), higher (new one from a higher class) or lower:
     *   stop   the playing one is stopped, the new one starts
     *   pause  the playing one is frozen and queued, the new one starts
     *   defer  the new one is queued and starts when it is its turn
     *   never  the new one is ignored like a begin ignored by restart
     * Returns whether the element may start now.
     */
    bool Engine::admit(std::size_t node)
    {
        std::size_t pc = nodes[node].parent;
        if (node == 0 || nodes[pc].media || nodes[pc].container->kind != ContainerKind::PriorityClass)
            return true;
        std::size_t excl = nodes[pc].parent;
        Runtime    &e    = nodes[excl];
        if (!e.playing || *e.playing == node)
        {
            e.playing = node;
            return true;
        }

        std::size_t      current     = *e.playing;
        std::size_t      current_pc  = nodes[current].parent;
        const Container &rules       = *nodes[current_pc].container;
        std::size_t      new_index   = classIndex(pc);
        std::size_t      cur_index   = classIndex(current_pc);
        Interrupt        rule        = new_index == cur_index ? rules.peers
                                     : new_index < cur_index ? rules.higher
                                                             : rules.lower;
        switch (rule)
        {
            case Interrupt::Stop:
                // no normal end: it must not start the queue or trigger endsync (garlic-lib: "not to jump to next")
                e.playing    = node;
                interrupting = true;
                stopNode(current);
                intervalEnded(current);
                interrupting = false;
                return true;
            case Interrupt::Pause:
                e.playing = node;
                pauseNode(current);
                e.queue.push_back({current, cur_index, true});
                return true;
            case Interrupt::Defer:
                if (!nodes[node].deferred)
                {
                    nodes[node].deferred = true;
                    e.queue.push_back({node, new_index, false});
                }
                return false;
            case Interrupt::Never:
                return false;
        }
        return false;
    }

    /// The playing element has ended: the next from the queue, highest class first, in a class the last queued.
    void Engine::playFromQueue(std::size_t excl)
    {
        Runtime &e = nodes[excl];
        while (!e.queue.empty() && !e.playing)
        {
            auto best = e.queue.end() - 1;
            for (auto it = e.queue.end() - 1; it != e.queue.begin();)
            {
                --it;
                if (it->priority_class < best->priority_class)
                    best = it;
            }
            Queued next = *best;
            e.queue.erase(best);

            Runtime &n = nodes[next.node];
            if (next.paused && n.paused)
            {
                e.playing = next.node;
                resumeNode(next.node);
            }
            else if (!next.paused && n.deferred)
            {
                n.deferred = false;
                tryStart(next.node, milliseconds(0)); // starts anew, expr is checked again
                settle(next.node);
            }
            // otherwise the entry is stale: the element was stopped or restarted meanwhile
        }
    }

    void Engine::subtree(std::size_t node, std::vector<std::size_t> &out) const
    {
        out.push_back(node);
        for (std::size_t child : nodes[node].children)
            subtree(child, out);
    }

    /**
     * Freezes an element with everything in it, garlic-lib: pauseAllTimers. Its media are paused, its dur times stop
     * and keep their rest. begin and end times go on counting ("pause in enhancedTimer do not stop counting"), but
     * fire only when the element is resumed, at once if they are due by then.
     */
    void Engine::pauseNode(std::size_t node)
    {
        std::vector<std::size_t> members;
        subtree(node, members);
        auto now = clock.monotonic();

        std::vector<Frozen> events;
        std::erase_if(schedule,
                      [&](const Scheduled &event)
                      {
                          if (std::ranges::find(members, event.node) == members.end())
                              return false;
                          events.push_back({event.time - now, event});
                          return true;
                      });
        std::make_heap(schedule.begin(), schedule.end(), std::greater<>{});
        frozen.emplace_back(node, std::move(events));

        for (std::size_t member : members)
            if (nodes[member].media && nodes[member].state == State::Active && !nodes[member].skipping &&
                !nodes[member].interrupted)
                pending.emplace_back(PauseMedia{nodes[member].instance});
        nodes[node].paused = true;
    }

    /// Thaws a paused element: its media resume, dur goes on with its rest, due begin and end times fire now.
    void Engine::resumeNode(std::size_t node)
    {
        auto entry = std::ranges::find_if(frozen, [&](const auto &f) { return f.first == node; });
        if (entry != frozen.end())
        {
            auto now = clock.monotonic();
            for (Frozen &f : entry->second)
            {
                bool fixed   = f.event.type == EventType::Begin || f.event.type == EventType::End;
                f.event.time = fixed ? std::max(f.event.time, now) : now + f.remaining;
                push(f.event);
            }
            frozen.erase(entry);
        }

        std::vector<std::size_t> members;
        subtree(node, members);
        for (std::size_t member : members)
            if (nodes[member].media && nodes[member].state == State::Active && !nodes[member].skipping &&
                !nodes[member].interrupted)
                pending.emplace_back(ResumeMedia{nodes[member].instance});
        nodes[node].paused = false;

        elementBegun(node);
        for (std::size_t member : members)
            if (nodes[member].media && nodes[member].state == State::Active && !nodes[member].skipping)
            {
                if (nodes[member].interrupted)
                    endInterrupted(member); // its video has gone meanwhile
                else
                    regionTaken(member);
            }
    }

    // ------------------------------------------------------------------ media

    /**
     * Starts a medium, garlic-lib: TImage/TVideo/…::prepareDurationTimers. Skipped (skip_delay) if
     *   - it is a prefetch: only downloaded,
     *   - an image, text, widget, brush or command has neither a dur that ends it (missing, 0, "media") nor an end,
     *   - the MediaSource does not have it.
     * Video and audio without dur play until the player reports the end. elapsed shortens the first dur (begin -2s).
     */
    void Engine::startMedia(std::size_t node, milliseconds elapsed)
    {
        Runtime     &m     = nodes[node];
        const Media &media = *m.media;
        if (media.kind == MediaKind::Prefetch)
        {
            media_source.prefetch(media);
            skip(node);
            return;
        }

        const Duration &dur       = media.timing.dur;
        bool            has_clock = dur.type == Duration::Type::Clock && dur.value.count() > 0;
        bool            intrinsic = media.kind == MediaKind::Video || media.kind == MediaKind::Audio;
        if (!intrinsic && !has_clock && dur.type != Duration::Type::Indefinite && media.timing.end.empty())
        {
            skip(node);
            return;
        }

        std::string source;
        if (media.kind != MediaKind::Brush)
        {
            auto resolved = media_source.resolve(media);
            if (!resolved)
            {
                skip(node);
                return;
            }
            source = *resolved;
            if (media.kind == MediaKind::Widget)
                source += media.query;
        }
        if (!admit(node))
        {
            if (media.kind != MediaKind::Brush)
                media_source.release(media); // deferred or ignored in an excl: not used
            return;
        }

        m.state             = State::Active;
        m.skipping          = false;
        m.instance          = ++next_instance;
        m.failed            = false;
        m.length            = milliseconds(0);
        m.started_at        = clock.now();
        m.remaining_repeats = media.timing.repeat_count;
        ++m.generation;
        makeRoom(node);
        pending.emplace_back(StartMedia{m.instance, &media, std::move(source), regionsOf(media)});
        if (has_clock)
        {
            at(timeBase() + dur.value - elapsed, node, EventType::SimpleEnd);
            planFadeOut(node, dur.value - elapsed);
        }
        elementBegun(node);
        regionTaken(node);
        announceBegin(node);
    }

    /// transOut fadeToColor: the medium ends in this time, so the fade begins trans_out before.
    void Engine::planFadeOut(std::size_t node, milliseconds left)
    {
        const Media &media = *nodes[node].media;
        if (media.trans_out > milliseconds(0) && !media.trans_out_color.empty() && hasPicture(media))
            at(timeBase() + std::max(left - media.trans_out, milliseconds(0)), node, EventType::FadeOut);
    }

    /// The player reports the end (or a failure): only counts if no dur decides, garlic-lib: finishIntrinsicDuration.
    void Engine::earlyEnd(std::size_t node)
    {
        if (!hasDur(nodes[node].media->timing) && !nodes[node].interrupted)
            mediaSimpleEnd(node);
    }

    /// One pass is over: repeat within the interval (same instance) or end of the interval.
    void Engine::mediaSimpleEnd(std::size_t node)
    {
        Runtime      &m      = nodes[node];
        const Timing &timing = m.media->timing;
        bool again = mayRepeat(node);
        bool anew  = again && m.interrupted; // max_videos: its decoder is gone, so the next pass is a new instance
        if (again && (!anew || startAgain(node)))
        {
            if (!timing.repeat_indefinite)
                --m.remaining_repeats;
            m.failed = false;
            if (!anew)
                pending.emplace_back(RepeatMedia{m.instance});
            if (timing.dur.type == Duration::Type::Clock && timing.dur.value.count() > 0)
            {
                at(timeBase() + timing.dur.value, node, EventType::SimpleEnd);
                planFadeOut(node, timing.dur.value);
            }
            else if (m.length > milliseconds(0))
                planFadeOut(node, m.length);
            return;
        }
        endMedia(node);
        intervalEnded(node);
    }

    /**
     * Stop command (or freeze command, see fill) and play log of the current instance. If its start has not been handed to the player yet (it ends in
     * the same poll() it began, e.g. displaced at once in an excl), both are dropped: it was never visible.
     */
    void Engine::endMedia(std::size_t node)
    {
        announceEnd(node);
        Runtime &m = nodes[node];
        m.decoding = false;
        interrupterEnded(m.instance);
        if (std::exchange(m.interrupted, false)) // released, frozen and in the play log since then
        {
            if (m.unseen || keepPicture(node))
                return;
            if (m.media->trans_out > milliseconds(0) && !m.failed)
                released.push_back(m.instance);
            else
                pending.emplace_back(StopMedia{m.instance});
            return;
        }
        if (m.media->kind != MediaKind::Brush)
            media_source.release(*m.media);
        if (dropUnseen(m.instance))
            return;
        dropPause(m.instance);
        if (keepPicture(node))
            pending.emplace_back(FreezeMedia{m.instance});
        else if (m.media->trans_out > milliseconds(0) && !m.failed && hasPicture(*m.media))
        {
            pending.emplace_back(FreezeMedia{m.instance}); // the player fades the last picture out
            released.push_back(m.instance);
        }
        else
            pending.emplace_back(StopMedia{m.instance});
        if (!m.failed && !m.media->log_content_id.empty())
            logger.played(m.media->log_content_id, m.started_at);
    }

    /// The player has not got the start of this instance yet: nothing of it is handed over.
    bool Engine::dropUnseen(InstanceId id)
    {
        bool unseen = std::ranges::any_of(pending,
                                          [&](const Command &command)
                                          {
                                              const auto *start = std::get_if<StartMedia>(&command);
                                              return start && start->id == id;
                                          });
        if (unseen)
            std::erase_if(pending, [&](const Command &command)
                          { return std::visit([&](const auto &c) { return c.id == id; }, command); });
        return unseen;
    }

    /// Paused or resumed in this poll() and stopped at once: only the stop counts.
    void Engine::dropPause(InstanceId id)
    {
        std::erase_if(pending,
                      [&](const Command &command)
                      {
                          const auto *resume = std::get_if<ResumeMedia>(&command);
                          const auto *pause  = std::get_if<PauseMedia>(&command);
                          return (resume && resume->id == id) || (pause && pause->id == id);
                      });
    }

    // ------------------------------------------------------------------ max_videos

    /**
     * A video starts: the ones that play the longest give up their decoder until it fits into max_videos. A video in
     * several regions counts once per region, the players open it for each. Paused videos (excl) count as well.
     */
    void Engine::makeRoom(std::size_t node)
    {
        if (config.max_videos == 0 || nodes[node].media->kind != MediaKind::Video)
            return;
        while (true)
        {
            std::size_t                videos = regionsOf(*nodes[node].media).size();
            std::optional<std::size_t> oldest;
            for (std::size_t i = 0; i < nodes.size(); ++i)
            {
                if (!nodes[i].decoding)
                    continue;
                videos += regionsOf(*nodes[i].media).size();
                if (!oldest || nodes[i].instance < nodes[*oldest].instance)
                    oldest = i;
            }
            if (!oldest || videos <= config.max_videos)
                break;
            interrupt(*oldest, nodes[node].instance);
        }
        nodes[node].decoding = true;
    }

    /// The video becomes a still image and has played until now; for the engine it goes on (dur, end, triggers).
    void Engine::interrupt(std::size_t node, InstanceId by)
    {
        Runtime &m       = nodes[node];
        m.decoding       = false;
        m.interrupted    = true;
        m.interrupted_by = by;
        media_source.release(*m.media);
        m.unseen = dropUnseen(m.instance);
        if (m.unseen)
            return;
        dropPause(m.instance);
        pending.emplace_back(FreezeMedia{m.instance});
        if (!m.failed && !m.media->log_content_id.empty())
            logger.played(m.media->log_content_id, m.started_at);
    }

    void Engine::interrupterEnded(InstanceId id)
    {
        if (config.max_videos == 0)
            return;
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].interrupted && nodes[i].interrupted_by == id)
            {
                nodes[i].interrupted_by = 0;
                endInterrupted(i);
            }
    }

    /// Without dur nothing else would end it: the player reports no end any more. A paused one ends at its resume.
    void Engine::endInterrupted(std::size_t node)
    {
        if (nodes[node].interrupted_by != 0 || hasDur(nodes[node].media->timing))
            return;
        for (std::size_t n = node; n != 0; n = nodes[n].parent)
            if (nodes[n].paused)
                return;
        at(timeBase(), node, EventType::SimpleEnd);
    }

    /// repeatCount of an interrupted video: the next pass starts it anew. False if its file is gone.
    bool Engine::startAgain(std::size_t node)
    {
        Runtime    &m      = nodes[node];
        auto        source = media_source.resolve(*m.media);
        if (!source)
            return false;
        InstanceId old = m.instance;
        m.instance     = ++next_instance;
        m.interrupted  = false;
        m.length       = milliseconds(0);
        m.started_at   = clock.now();
        ++m.generation;
        for (Runtime &other : nodes) // the ones it interrupted go on waiting for it
            if (other.interrupted && other.interrupted_by == old)
                other.interrupted_by = m.instance;
        if (!m.unseen)
            released.push_back(old); // after the start: the still image stays until the video has its first picture
        makeRoom(node);
        pending.emplace_back(StartMedia{m.instance, m.media, std::move(*source), regionsOf(*m.media)});
        return true;
    }
}
