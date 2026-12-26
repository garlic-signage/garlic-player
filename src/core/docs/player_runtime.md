# player_runtime

`PlayerRuntimeApi` is the one interface of the core for the frontends (SDL, Java, JS, ESP32). Namespace
`garlic::core`. garlic-lib: `LibFacade`. It owns all modules, connects them and is driven by `poll()` from one
thread. The frontend only shows: it gets events and reports what only it knows. It never talks to the downloader,
the engine or the database directly.

```cpp
StdFileSystem fs;           // WASM: OPFS, ESP32: LittleFS …
SystemClock   clock;
CurlTransport http;         // WASM: Fetch, ESP32: esp_http_client

PlayerRuntimeConfig config;
config.ini_path  = …;  config.cache_dir = …;  config.log_dir = …;
config.version   = "2.0";
config.index_uri = command_line_uri;                          // empty: the one in the ini
config.supports  = [](const smil::Media &m) { return …; };    // what the frontend can show
config.random_seed = std::random_device{}();
config.supervisor  = &supervisor;                             // launcher, daemon, service; nullptr: none
config.uuid        = launcher_uuid;                           // only for a new player; empty: a random one

PlayerRuntimeApi runtime(fs, clock, http, config);
if (auto started = runtime.start(); !started) … started.error()

while (running)
{
    for (const CoreEvent &event : runtime.poll())
        std::visit(frontend, event);
    wait until runtime.nextDeadline() or input
}
// input: runtime.mediaFinished(id), mediaFailed(id, error, reason), elementActivated(id), accessKey('a')
```

## Interface

| Frontend → core            | Meaning                                                           |
|----------------------------|-------------------------------------------------------------------|
| `start()`                  | load the configuration, open the database, start the HTTP server and the index |
| `poll()`                   | work off what is due, return the events                           |
| `nextDeadline()`           | when `poll()` is needed next                                      |
| `mediaFinished(id)`        | a video or audio ended by itself                                  |
| `mediaTimeLeft(id, left)`  | a video with `transOut` `fadeToColor` shows its first picture and ends in this time |
| `mediaFailed(id, error, reason)` | a medium could not be played; error and reason for the event ([smil](smil.md)) |
| `elementActivated(id)`     | touch or click on a medium                                        |
| `accessKey(key)`           | a key was pressed                                                 |
| `notify(name)`             | a notification for `notify(…)` triggers                           |
| `screenshotTaken(path)`    | the JPEG of a `Screenshot` event is saved: the REST API answers   |
| `cachesCleared()`          | a `ClearCaches` event is handled (web cache cleared, if asked): the core restarts |
| `logWarning(category, text)` | a warning of the frontend into `debug.log`, also before `start()`, e.g. the watchdog of the Android player |
| `playerSettings()`         | what the settings dialog shows: player name, index URI, HTTP server on/off and port |
| `changePlayerSettings(s)`  | check and store them; error text of the core if not valid         |
| `debugInfo()`              | resources and identity for the debug dialog                       |
| `applyConfigurationFile(path)` | a local `configuration.xml` now, e.g. from the launcher: like the task `updateSettings`, the index is loaded again |
| `remainingTime(id)`        | time until a playing instance ends by its `dur` or `end`, rounded up; for the deep standby of `adapi:blankScreen` |
| `configuration()`          | read and change any setting                                       |
| `stop()`                   | stop the playback (standby, quitting); the `StopMedia` come with the next `poll()` |

`poll()` returns **one ordered list** of `CoreEvent`:

| Event                                   | Meaning                                                     |
|-----------------------------------------|-------------------------------------------------------------|
| `StartMedia`, `StopMedia`, `RepeatMedia`, `PauseMedia`, `ResumeMedia` | from the engine ([smil](smil.md#engine)) |
| `NewLayout{document, backgrounds}`      | a new index: build the regions anew (`document->head`); background images that are there |
| `BackgroundImage{src, path}`            | a background image of the current layout is downloaded      |
| `ClearCaches{player, web}`              | the core has cleared its cache if `player`; the frontend clears the web cache if `web`, then always `cachesCleared()` |
| `Screenshot{path}`                      | REST `/v2/task/screenshot`: save a JPEG of the screen to `path`, then `screenshotTaken(path)` |
| `DeviceSettings{volume, brightness}`    | master volume and brightness of the configuration, 0…100 or not set: at the start and when a configuration changes them; the frontend passes them to the supervisor |
| `Downloads{done, total, bytes_done, bytes_total}` | the downloads of the media (not the index or task files) whenever they change: done of total files since no medium was downloading, and the bytes of the running media download that started first (`bytes_total` 0: size unknown), at most every percent; `{0, 0}` when no medium is downloading any more. The frontend shows "Loading done+1 / total" with a bar of these bytes until the first medium of a layout |

## Supervisor

`player_runtime/supervisor.hpp`. What stands over the player and may do what the player may not: the launcher on
Android (or the display firmware, e.g. Philips over SICP), garlic-daemon on Unix, a service on Windows. garlic-lib:
`Launcher`. The core decides what has to be done and calls the interface, the platform part of the player implements
it and passes it on. Given as `config.supervisor`, it must outlive the runtime and is called in the thread of the core.

| Core → supervisor        | When                                                                        |
|--------------------------|-----------------------------------------------------------------------------|
| `reboot(task_id)`        | restart the device: task `shutdownPlayer` (its id), after `applyCommand` (its id, like garlic-lib, otherwise a black screen), the schedule (`"DailyReboot"`), REST `/v2/task/reboot` (`"httpd: <local time>"`) |
| `installSoftware(path)`  | task `firmwareUpdate`: the downloaded and checked software is in the cache  |

Without a supervisor (`nullptr`) both only write a warning of category `Supervisor` to `debug.log`.

The protocol between the player and its supervisor: [supervisor_protocol](supervisor_protocol.md).

One list instead of several, because the order counts: at a new index first the `StopMedia` of the old one, then
`NewLayout`, then the `StartMedia` of the new one.

**The document of `NewLayout`** is a `shared_ptr<const smil::Document>`: the frontend keeps it until the next
`NewLayout`, because `StartMedia::media` points into it. So the old document lives exactly as long as the frontend can
still read it, also when the core runs in another thread.

**Background images** (`backgroundImage` of root-layout and regions) are downloaded like media, but the index does not
wait for them. `NewLayout::backgrounds` maps the value of the SMIL to the local path (or URL, if not cacheable) of the
ones that are already there; each other one follows as `BackgroundImage` when it is downloaded. `none`, `inherited`
and empty values are no images.

## Inside

```
start()
├── configuration (version, cache and log directory, index URI from the command line)
├── inventory database <log_dir>/garlic.db (database_path)
├── download queue, IndexManager, MediaManager, Reporter, TaskScheduler (need the loaded configuration)
├── tasks.checkPending()            a restart or firmware update from before is confirmed
├── configuration_file (-c)         applied like the task updateSettings; then the index URI of the command line
│                                   again (it wins) and the user agent anew; missing or broken: an event only
├── HTTP server with the REST API, if httpd/enabled (and built with libmicrohttpd)
├── restart schedule
└── index.start()

poll()
├── transport, download queue       results: index → IndexManager, task files → TaskScheduler, else → MediaManager
├── IndexManager, Reporter, HTTP server
├── scheduled restart due?          → supervisor.reboot("DailyReboot")
├── every 5 minutes                 disk, memory and CPU to debug.log (garlic-lib: ResourceMonitor)
└── engine                          → StartMedia …

new valid index
├── the old engine stops            → StopMedia
├── document and engine are swapped; the old document lives on in the NewLayout the frontend still keeps
├── media.load(), reporter.subscribe(), tasks.subscribe()
├── NewLayout with the background images that are there; the others are remembered for BackgroundImage
└── the new engine starts
```

- **Tasks**: `ApplyConfiguration` loads the index again and plans the restart anew (the core does it).
  `ClearCaches` with `player`: the core empties the cache directory and the inventory table, then the event goes to
  the frontend. It clears the web cache and calls `cachesCleared()`, only then the core restarts through the
  supervisor, like garlic-lib, which deleted the web cache before the restart. `InstallSoftware` and `Reboot` go to
  the supervisor.
- **Restart schedule** like garlic-lib (`tools/reboot`): `schedule/reboot_days` English weekdays separated by spaces,
  `schedule/reboot_time` `HH:mm:ss` (03:00 if missing), the next time within a week (`nextReboot()`, tested).
- **nextDeadline()**: the earliest time of engine, index, reports, restart and resource log. While downloads or report
  uploads run or the HTTP server is on at most 100 ms, because curl and libmicrohttpd run without threads of their own. An ESP32
  without HTTP server can really sleep.
- **System information**: `config.system_info` for the reports; empty means `system::collectSystemInfo` where the
  module exists (native platforms). WASM and ESP32 give their own.
- **Space in the cache**: `config.free_space` gives the free bytes of the cache's disk; empty means
  `system::diskSpace` where the module exists. With it the downloader, the widgets and `/v2/files/new` remove the
  longest unread files when the disk is full ([content](content.md#space-in-the-cache-cachespace)).
- **One thread**: everything runs in the thread that calls `poll()`; `ThreadedRuntime` moves that into a thread of
  its own (below).
- Playlists from the hub repeat their body (`repeatCount="indefinite"`): media that are still downloading at the
  first start are skipped and follow in a later run, like in garlic-lib.

- **REST API**: its actions go to the runtime: `notify` to the engine, `reboot` to the supervisor, `screenshot` as event,
  `app/start` and `app/switch` load the stored index again, `app/exec` plays a temporary index
  ([rest_api](rest_api.md)).

## Settings dialog

The frontends only show the fields; reading, checking and storing is done here (garlic-lib: `ConfigDialog`, the same
for every Qt player). Standby and restarts come from the CMS and are not in the dialog.

```
changePlayerSettings({player_name, index_uri, httpd_enabled, httpd_port})
├── index URI checked (Configuration::validateIndexUri)   invalid: its error text, nothing stored
├── port 1..65535 if the server is on                     otherwise "invalid port"
├── HTTP server changed? the new one starts first, then the old one stops
│     port in use: error text, nothing stored, the old server runs on
├── stored: player_name, index_uri, httpd/enabled, httpd/port
├── user agent of the downloads anew (the reports read it at every upload)
└── index loaded again (garlic-lib: initParser after the dialog, also without a change)
```

Running requests of a stopped server get 503, like when the player quits.

## Debug dialog

`debugInfo()` gives what the debug dialog of garlic-lib showed (DebugInfos, ResourceMonitor): title of the index, user
agent, the version of the player (`version`, from the file VERSION, in the title of the dialog), disk of the cache and memory of the system (from `system_info`), memory and threads of the player
(`system::processInfo`) with their maxima since the start and the time of the memory maximum. The maxima are updated at
every call and with the resource log every 5 minutes, which now writes them to debug.log too. New: the CPU load of the
player with its processes (`cpu`, in percent of all cores, since the previous `debugInfo()`, empty at the first call)
and the highest 5-minute average of the resource log (`cpu_max`, `cpu_max_time`); the log writes that average as `cpu`,
the first log too (the core takes a first sample at the start). `cpuUsage` of the system report is measured apart,
since the previous system report (reports.md). Beside it the load of the whole system (`cpu_system`, same interval, no
maximum: it cannot be put down to the player), empty on Android. The temperatures of CPU, RAM and SSD in °C
(`temperature_cpu`, `temperature_ram`, `temperature_ssd`) and whether the device throttles (`throttling`), see
system.md. Without the system module
(WASM, ESP32) the player values stay 0 and the others empty, unless the frontend gives a `system_info`.
New: the running downloads (`downloads`, in the order they started, with received bytes and size; the name is the
`title` of the medium in the SMIL, otherwise the file name of the URL) and how many wait (`downloads_waiting`).

## ThreadedRuntime

Header: `player_runtime/threaded_runtime.hpp`. For native frontends whose UI thread must not wait for the core
(downloads, SQLite, HTTP server). The `PlayerRuntimeApi` is created, started, polled and destroyed in one thread of
the helper, so curl, libmicrohttpd and SQLite still see only one thread. WASM (no threads) and ESP32 (own loop) use
the `PlayerRuntimeApi` directly.

```cpp
ThreadedRuntime runtime(fs, clock, http, config, [&] { /* in the core thread: wake the UI thread */ });
if (auto started = runtime.start(); !started) … started.error()      // waits for PlayerRuntimeApi::start()

runtime.post([id](PlayerRuntimeApi &r) { r.mediaFinished(id); });   // from any thread, runs before the next poll()
for (const CoreEvent &event : runtime.takeEvents()) …                 // in the UI thread after the wake
runtime.stop();                                                       // also the destructor: ends and joins the thread
```

```
core thread
├── PlayerRuntimeApi runtime(…); runtime.start()   → result to start(), an error ends the thread
└── until stop():
    ├── the posted calls, in their order
    ├── runtime.poll() → events appended under the mutex, then wake() if there are new ones
    └── wait until nextDeadline() (measured with the runtime's clock) or until post()/stop()
```

- Every call of the frontend goes through `post()`, also `configuration()`; nothing returns a value directly. A
  result goes back the way the frontend chooses (e.g. a promise or a queued signal in the call).
- `wake` runs in the core thread; with SDL e.g. `SDL_PushEvent` of a user event, which wakes the main loop.
- `fs`, `clock` and `transport` are used only by the core thread after `start()`.
- After `stop()` the events not taken can still be taken; `start()` again creates a new runtime.

## Decisions

- **One class for the frontend.** Every frontend (SDL, JS, later Java, ESP32) knows only this interface, the
  logic exists once. In garlic-lib the player did part of it itself: it wrote the play log, put the URL of web pages
  and widgets together and read fit and volume from the parser objects.
- **The name.** It is not only a facade: it owns and builds the modules and mediates between them. `Player` would be
  confused with the frontends, `PlayerApi` with the REST API, so it is `PlayerRuntimeApi`.
- **One ordered event list** instead of several channels, because the order counts at an index change.
- **`NewLayout` carries the document as `shared_ptr`.** With the core in its own thread a plain pointer was unsafe: the
  core could free the old document while the UI thread still read `StartMedia` of it.
- **Background images in `NewLayout`, later ones as `BackgroundImage`.** A call like `locate()` cannot return a value
  through `post()`, and at the first index the images are usually not there yet, because the index does not wait for
  them; without the event the frontend would never get them.
- **`ThreadedRuntime` comes with the core**, otherwise every native frontend writes the same loop with mutex and wake
  up, and that is where the bugs are. The price: calls through `post()` are asynchronous, and `wake` runs in the core
  thread, so the frontend has to move it into its UI thread.
- **`nextDeadline()` at most 100 ms while downloads or report uploads run or the HTTP server is on**, because curl and libmicrohttpd run
  without threads and need `poll()`. Without both an ESP32 can sleep until the next time of the engine.
- **Settings dialog and debug info in the core.** Reading, checking and storing exists once; every frontend has its
  own dialog on the same two calls (garlic-lib had one dialog for its Qt players). Standby and restarts stay with
  the CMS; the HTTP server got its two fields (on, port; 8080 and on by default). A port in use stores nothing and
  keeps the old server. OK loads the index again, like garlic-lib.
- **`-c config.xml` at every start**, before the first index, and an index URI of the command line still wins, the
  order of garlic-lib. So the file overwrites what was changed in the dialog meanwhile, like before. A missing or
  broken file is an event now instead of silence.
- **`system_info` and `free_space` can be given**, so WASM and ESP32 (no system module) fill them themselves.
- **A `Supervisor` interface instead of events for restart and installation.** Launcher, daemon and service get the
  same commands; only the way to them differs (JNI and broadcasts, SICP, a socket, a pipe). So the core decides once
  what has to be done, and every player has one counterpart per platform that passes it on. The core knows no
  platform: Java and SICP stay in the player. The name: "host" already means what calls `poll()`.
- **Only restart and installation are in the interface**, what the core itself decides. The screen of
  `adapi:blankScreen` is a matter of the frontend (`ScreenControl` of the sdl player). uuid, name and content URL of a
  supervisor are only start values (`PlayerRuntimeConfig::uuid`, the index URI); the player stays the one truth of its
  settings ([supervisor_protocol](supervisor_protocol.md#settings)).

## When something goes wrong

- `debug.log`: `Httpd not started: …`, and every 5 minutes one line of category `Develop` with disk, memory, player
  memory, threads and CPU (5-minute average) with their maxima, the CPU load of the whole system (`system`), the temperatures and `throttling true`/`false` (`-` where unknown).
- **Nothing plays after a new index**: `SMIL_OPEN_ERROR` (the old index plays on), or the frontend dropped the
  document of the last `NewLayout` too early.
- **Calls of the frontend seem to be ignored**: with `ThreadedRuntime` they run only before the next `poll()`, their
  results come with the events after the wake.
- **A pending restart or firmware** is confirmed by `tasks.checkPending()` in `start()` ([tasks](tasks.md)).
- **No restart after `applyCommand`**: the frontend did not call `cachesCleared()`.
- **No restart, no installation**: without a supervisor `debug.log` has `Supervisor` `none, no restart: <task_id>` or
  `none, software not installed: <path>`. With one, the counterpart of the platform did not pass it on.
- Tests: `tests/player_runtime/test_player_runtime_api.cpp` (the whole runtime on fakes, database `:memory:`),
  `test_reboot_schedule.cpp`, `test_threaded_runtime.cpp` (real clock, also run under ThreadSanitizer).
