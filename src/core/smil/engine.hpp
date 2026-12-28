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
#ifndef GARLIC_CORE_SMIL_ENGINE_HPP
#define GARLIC_CORE_SMIL_ENGINE_HPP

#include "common/clock.hpp"
#include "logger/logger.hpp"
#include "smil/document.hpp"
#include "smil/expr.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace garlic::core::smil
{
    /// One start of a medium. Played three times means three instances.
    using InstanceId = std::uint32_t;

    /// Show a medium. The player reads fit, soundLevel, kind … from media.
    struct StartMedia
    {
        InstanceId               id = 0;
        const Media             *media = nullptr; // points into the Document
        std::string              source;          // local path or URL, widgets with their query
        std::vector<std::size_t> regions;         // indexes into Head::regions, all regions with this name
    };

    /**
     * fill: the instance has ended, but its last picture stays until its StopMedia. The player keeps a still image and
     * frees everything else (decoder, web page, file: a new version may replace it now).
     *
     * If something follows, the commands come in this order: FreezeMedia old, StartMedia new, StopMedia old, often in
     * one poll(). For a change without a black flash the player removes a still image only when the newer medium in its
     * region shows its first picture (or is stopped), not already with the StopMedia.
     *
     * transIn, transOut (Media::trans_in, trans_out): the player fades the still image out over the newer medium, with
     * the trans_in of that one, else its own trans_out; if nothing follows, to the background with its trans_out. A
     * medium with trans_out is therefore always frozen, without fill its StopMedia comes in the same poll().
     *
     * EngineConfig::max_videos: also a video that has not ended but gives its decoder to a newer one.
     */
    struct FreezeMedia
    {
        InstanceId id = 0;
    };

    /// transOut fadeToColor: the medium ends in trans_out. The player fades it into trans_out_color while it goes on
    /// playing; its FreezeMedia and StopMedia follow at the end. Without it (the end was not known) the player fades
    /// after the end.
    struct FadeOutMedia
    {
        InstanceId id = 0;
    };

    struct StopMedia
    {
        InstanceId id = 0;
    };

    /// repeatCount: play the instance again from the beginning (video, audio); an image just stays.
    struct RepeatMedia
    {
        InstanceId id = 0;
    };

    struct PauseMedia
    {
        InstanceId id = 0;
    };

    struct ResumeMedia
    {
        InstanceId id = 0;
    };

    using Command = std::variant<StartMedia, FadeOutMedia, FreezeMedia, StopMedia, RepeatMedia, PauseMedia, ResumeMedia>;

    /// Access to the media cache, garlic-lib: MediaManager.
    class MediaSource
    {
        public:
            virtual ~MediaSource() = default;

            /// Local path, or the URL of an uncachable medium; nullopt = not available, the element is skipped.
            virtual std::optional<std::string> resolve(const Media &media) = 0;

            /// <prefetch>: only download, nothing is shown.
            virtual void prefetch(const Media &media) = 0;

            /// An instance that got its source from resolve() has ended: the file is not used by it any more
            /// (e.g. an updated version may replace it now). Every successful resolve() gets one release().
            virtual void release(const Media &media) = 0;
    };

    struct EngineConfig
    {
        std::string player_id;   // smil-playerId() in expr
        std::string player_name; // smil-playerName() in expr

        /// Start value of the random generator for <seq> with pickNumber (shuffled once per engine). The host passes a
        /// random value (e.g. std::random_device); tests a fixed one, so the order is the same on every platform.
        std::uint32_t random_seed = 0;

        /// A skipped element (missing medium, no dur, prefetch …) ends after this time, garlic-lib: skipElement.
        /// It counts as ended like any other child (e.g. for endsync="first"), and a repeating container of skipped
        /// elements takes time instead of looping without end in one poll().
        std::chrono::milliseconds skip_delay{100};

        /// Times that follow from an event (dur, skip_delay, begin offsets, syncbase triggers) count from the time the
        /// event was planned for, not from when poll() handled it, so the small delay of every poll() does not add up.
        /// If poll() comes later than this (standby, a hang), they count from now instead: nothing is caught up.
        std::chrono::milliseconds catch_up_limit{500};

        /// Videos that may play at the same time, for devices with few video decoders; 0 = no limit. One more video
        /// interrupts the one that plays the longest: it becomes a still image (FreezeMedia) for the rest of its dur,
        /// without dur until the video that interrupted it has ended.
        std::size_t max_videos = 0;
    };

    /// Why a medium could not be played, as only the frontend knows it; the events of IAdea (source MediaPlayer). The
    /// numbers cross the borders to Java and JavaScript.
    enum class MediaError
    {
        NotAvailable = 0, // MEDIA_NOT_AVAILABLE: the file is not there
        Open         = 1, // MEDIA_OPEN_ERROR: it does not start (format, decoder, unknown command)
        Playback     = 2  // MEDIA_PLAYBACK_ERROR: it stops while playing
    };

    /**
     * Plays a SMIL Document: events in, commands out. No timers and no threads: the host calls poll() and collects
     * the commands. All callbacks of the player (mediaFinished …) only change the state; their commands come with the
     * next poll(). The Document must live as long as the engine.
     */
    class Engine
    {
        public:
            Engine(const Document &document, const common::Clock &clock, MediaSource &media, logger::Logger &logger,
                   EngineConfig config = {});

            void start(); ///< the body begins
            void stop();  ///< stops everything, e.g. for a new index

            /// Works off everything that is due and returns the commands for the player.
            std::vector<Command> poll();

            /// When poll() is needed next; nullopt = only after an event of the player.
            std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;

            /// The medium ended by itself (video, audio). Ignored if a dur decides the end.
            void mediaFinished(InstanceId id);

            /// The video plays and ends by itself in this time, for the FadeOutMedia of a video without dur. Once per
            /// instance, with the first picture; a repeat takes the same time again.
            void mediaTimeLeft(InstanceId id, std::chrono::milliseconds left);

            /**
             * The medium could not be played. Like an early end: a dur still decides the end, no play log. An event of
             * the error (MEDIA_NOT_AVAILABLE, MEDIA_OPEN_ERROR, MEDIA_PLAYBACK_ERROR) with the reason of the frontend,
             * once an hour per medium and error, so a medium that fails at every loop does not flood the event log,
             * but the hourly uploads show while it keeps failing.
             */
            void mediaFailed(InstanceId id, MediaError error = MediaError::Open, std::string_view reason = {});

            /// A key was pressed: accesskey(…) triggers.
            void accessKey(char key);

            /// Notification from outside (REST API /v2/task): notify(…) triggers.
            void notify(std::string_view name);

            /// Touch or click on a medium: id.activateEvent and id.click triggers.
            void elementActivated(InstanceId id);
            /**
             * When the playing instance ends by its own dur or end attribute, the earlier of both. nullopt: no time is
             * planned (no dur and no timed end, an end with a trigger, paused) or it does not play. The end of its
             * containers is not counted. For the deep standby of adapi:blankScreen; garlic-lib: determineNextEndTime.
             */
            std::optional<std::chrono::steady_clock::time_point> plannedEnd(InstanceId id) const;

        private:
            enum class State
            {
                Idle,
                Waiting, // activated by the parent, waits for a begin time (or a trigger)
                Active,  // plays (or is skipped for skip_delay)
                Ended    // no further begin in this activation
            };

            /// An excl child that waits to play: paused (resumed with its rest) or deferred (started anew).
            struct Queued
            {
                std::size_t node;
                std::size_t priority_class; // index in the excl, 0 = highest
                bool        paused;
            };

            /// Runtime state of one node of the tree; the tree itself stays unchanged.
            struct Runtime
            {
                const Media             *media     = nullptr;
                const Container         *container = nullptr;
                std::size_t              parent    = 0; // the body is its own parent
                std::vector<std::size_t> children;

                State         state      = State::Idle;
                std::uint32_t generation = 0; // per interval: old dur/skip events are ignored
                std::uint32_t activation = 0; // per activation by the parent: old begin/end events are ignored
                int           remaining_repeats = 1;
                int           pending_begins    = 0;     // begin times of this activation still to come
                int           pending_ends      = 0;     // end times of this activation still to come
                bool          open_begin        = false; // begin="indefinite" or a trigger: waits for it
                bool          open_end          = false; // end with a trigger: later begins stay valid (standard)
                bool          started_once      = false; // for restart="never"
                bool          announced         = false; // its begin triggers have fired, its end ones are due

                // container
                std::vector<std::size_t>              run_order;        // seq: the children of this run
                std::size_t                           next_child = 0;   // seq: index into run_order
                std::vector<std::size_t>              pick_order;       // seq with pickNumber: shuffled once
                std::size_t                           pick_next = 0;    // seq with pickNumber: index into pick_order

                // media
                InstanceId                            instance = 0;
                bool                                  failed   = false;
                std::chrono::milliseconds             length{0}; // of a video, from the player; 0 = not known
                bool                                  skipping = false; // skipped, ends after skip_delay
                bool                                  deferred = false; // excl: waits in the queue to start
                bool                                  paused   = false; // excl: frozen in the queue
                bool                                  decoding = false; // a video that counts for max_videos
                bool                                  interrupted = false; // max_videos: only a still image is left
                bool                                  unseen      = false; // interrupted before the player got its start
                InstanceId                            interrupted_by = 0;  // 0: that one has ended

                // excl
                std::optional<std::size_t> playing;   // the one child that plays
                std::vector<Queued>        queue;     // paused or deferred children
                std::chrono::system_clock::time_point started_at; // for the play log
            };

            static constexpr std::size_t no_wallclock = static_cast<std::size_t>(-1);

            /// Who waits for a trigger: an element whose begin or end lists it.
            struct Listener
            {
                enum class Symbol
                {
                    Begin,   // id.begin, id.beginEvent
                    End,     // id.end, id.endEvent
                    Activate // id.activateEvent, id.click
                };
                std::size_t               node;
                bool                      is_end;
                Symbol                    symbol = Symbol::Begin;
                std::chrono::milliseconds offset{0};
            };

            /// Same time: ends before begins, so an interval that ends when the next begins makes room for it.
            enum class EventType
            {
                SimpleEnd, // dur of a medium or a container has elapsed
                Skipped,   // skip_delay of a skipped element has elapsed
                End,       // a time of the end attribute
                Begin,     // a time of the begin attribute
                FadeOut    // transOut of a medium begins, trans_out before its end
            };

            struct Scheduled
            {
                std::chrono::steady_clock::time_point time;
                std::uint64_t                         order; // same time: first come, first served
                std::size_t                           node;
                std::uint32_t                         generation;
                EventType                             type;
                std::size_t                           wallclock = no_wallclock; // index in begin/end: next occurrence
                std::chrono::milliseconds             elapsed{0};               // begin in the past: rest of dur
                std::chrono::local_seconds            occurrence{};             // wallclock: the time it stands for

                bool operator>(const Scheduled &other) const
                {
                    if (time != other.time)
                        return time > other.time;
                    if (type != other.type)
                        return type > other.type;
                    return order > other.order;
                }
            };

            /// Events of a paused subtree: dur keeps its remaining time, begin and end their fixed time.
            struct Frozen
            {
                std::chrono::steady_clock::duration remaining;
                Scheduled                           event;
            };

            /// fill: an ended instance whose last picture is still shown.
            struct Still
            {
                InstanceId  instance;
                std::size_t node;   // the medium
                std::size_t origin; // the element whose fill keeps it: the medium or a container around it
                std::size_t holder; // the parent of origin: the picture stays at most until its end
                Fill        fill;   // fill of origin, never Remove
            };

            /// A container that is being ended with everything in it: its fill decides about the pictures.
            struct Cut
            {
                std::size_t container;
                Fill        fill;
                bool        repeats; // only the run is over, the next one follows at once
            };

            const Document        &document;
            const common::Clock   &clock;
            MediaSource           &media_source;
            logger::Logger        &logger;
            /// event name and src → when last reported: once an hour while a medium keeps failing
            std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> failed_media;
            static constexpr std::chrono::hours failed_media_interval{1};
            EngineConfig           config;

            std::vector<Runtime>   nodes; // [0] is the body
            std::vector<Scheduled> schedule; // min-heap (std::push_heap with std::greater): the next event first
            std::vector<std::pair<std::size_t, std::vector<Frozen>>> frozen; // paused node → its events
            std::uint64_t          next_order    = 0;
            InstanceId             next_instance = 0;
            std::vector<Command>   pending;
            std::vector<Still>      stills;
            std::vector<InstanceId> released; // stills to remove: StopMedia at the end of poll(), after the starts
            std::optional<Cut>      cut;      // only while a container ends its children
            std::mt19937           random;
            bool                   interrupting = false; // excl stop: the end of the stopped element is no normal end
            /// While poll() handles an event: the time it was planned for (catch_up_limit), else nullopt.
            std::optional<std::chrono::steady_clock::time_point> event_time;
            /// While start() or poll() runs: both clocks read once (clockNow()).
            std::optional<std::pair<std::chrono::steady_clock::time_point, std::chrono::system_clock::time_point>>
                clock_snapshot;
            std::chrono::local_days document_day{}; // the day of start(), for wallclocks without a date

            std::map<std::string, std::vector<Listener>, std::less<>> by_source; // "img1" → listeners of img1.…
            std::map<char, std::vector<Listener>>                      by_accesskey;
            std::map<std::string, std::vector<Listener>, std::less<>> by_notify;

            void        addNode(const Node &node, std::size_t parent);
            void        at(std::chrono::steady_clock::time_point time, std::size_t node, EventType type,
                           std::size_t wallclock = no_wallclock, std::chrono::milliseconds elapsed = {});
            void        push(Scheduled event);
            Scheduled   pop();
            std::optional<std::size_t> findInstance(InstanceId id) const;
            const std::string         &idOf(std::size_t node) const;
            std::vector<std::size_t>   regionsOf(const Media &media) const;

            bool hasDur(const Timing &timing) const; // dur with a time or indefinite: the dur decides the end
            bool isEmpty(std::size_t container) const; // no elements; for an excl: in none of its priorityClasses
            const Timing &timingOf(std::size_t node) const;

            // triggers
            void registerListeners(std::size_t node);
            void fire(std::size_t node, Listener::Symbol symbol);
            void deliver(const Listener &listener);
            void announceBegin(std::size_t node);
            void announceEnd(std::size_t node);
            bool scheduleWallclock(std::size_t node, std::size_t index, bool is_end, std::chrono::local_seconds after = {},
                                   std::optional<std::chrono::steady_clock::time_point> planned = std::nullopt);
            std::optional<std::chrono::milliseconds> wallclockBegunAgo(const Wallclock &wallclock) const;
            /// A wallclock without a date gets the day the document began (SMIL); all others stay as they are.
            Wallclock resolved(const Wallclock &wallclock) const;
            /// Monotonic and system time read together once per start() and poll(): two wallclocks with the same time
            /// are then due at exactly the same moment, and the document order decides between them.
            std::pair<std::chrono::steady_clock::time_point, std::chrono::system_clock::time_point> clockNow() const;

            // lifecycle of every element
            void activate(std::size_t node);
            /// The time following times count from: the planned time of the event in hand, else now.
            std::chrono::steady_clock::time_point timeBase() const;
            void tryStart(std::size_t node, std::chrono::milliseconds elapsed);
            void skip(std::size_t node);
            void endEvent(std::size_t node);
            void intervalEnded(std::size_t node);
            void settle(std::size_t node);
            void stopNode(std::size_t node);
            bool mayRepeat(std::size_t node) const;

            // containers
            void startContainer(std::size_t container, std::chrono::milliseconds elapsed);
            void beginRun(std::size_t container, std::chrono::milliseconds elapsed);
            std::vector<std::size_t> pickChildren(std::size_t container);
            void playNext(std::size_t container);
            void childEnded(std::size_t container, std::size_t child);
            void childrenDone(std::size_t container);
            void containerSimpleEnd(std::size_t container);
            void stopChildren(std::size_t container);
            void cutChildren(std::size_t container, bool repeats);

            // fill
            std::size_t holderOf(std::size_t node) const;
            bool        contains(std::size_t container, std::size_t node) const;
            bool        keepPicture(std::size_t node);
            template <typename Condition>
            void releaseStills(Condition condition);
            void leaveStills(std::size_t container);
            void elementBegun(std::size_t node);
            void regionTaken(std::size_t node);

            // excl
            void startPriorityClass(std::size_t priority_class);
            bool admit(std::size_t node);
            void playFromQueue(std::size_t excl);
            void pauseNode(std::size_t node);
            void resumeNode(std::size_t node);
            void subtree(std::size_t node, std::vector<std::size_t> &nodes_out) const;
            std::size_t classIndex(std::size_t priority_class) const;

            // media
            void startMedia(std::size_t node, std::chrono::milliseconds elapsed);
            void mediaSimpleEnd(std::size_t node);
            void planFadeOut(std::size_t node, std::chrono::milliseconds left);
            void endMedia(std::size_t node);
            void earlyEnd(std::size_t node);
            bool dropUnseen(InstanceId id);
            void dropPause(InstanceId id);

            // max_videos
            void makeRoom(std::size_t node);
            void interrupt(std::size_t node, InstanceId by);
            void interrupterEnded(InstanceId id);
            void endInterrupted(std::size_t node);
            bool startAgain(std::size_t node);
    };
}

#endif // GARLIC_CORE_SMIL_ENGINE_HPP
