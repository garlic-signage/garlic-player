# smil

SMIL parser. Namespace `garlic::core::smil`.

```cpp
auto document = smil::parse(xml);          // std::expected<Document, ParseError>
if (!document)
    logger.error("SmilParser", std::format("line {}: {}", document.error().line, document.error().message));
else
    for (const auto &region : document->head.regions) ...
```

The parser only reads: it turns the SMIL into plain data and has no timers, signals, downloads or other side effects.
Playing (timing, `seq`/`par`/`excl`, triggers) is the business of the engine, starting reports and tasks or waiting
for background images the business of the integration. libxml2 is only used in `parser.cpp`; network access is
disabled.

`parse` fails only if the XML is broken (with line number) or the root element is not `<smil>`. Everything else
that is missing gets the default values of garlic-lib, unknown elements and attributes are ignored. Element names
are compared without namespace prefix.

Status: the parser is complete, and so are the runtime functions `wallclockTriggers` and `evaluateExpr`. The engine
plays everything the parser reads: media, `seq`, `par`, `excl`, `begin`/`end` with offsets, wallclock, syncbase,
events, accesskey and notify, `restart` and `expr`. The integration is in [content](content.md), [reports](reports.md)
and [player_runtime](player_runtime.md).

## How the parser works

### Files

| File           | Content                                                                 |
|----------------|-------------------------------------------------------------------------|
| `document.hpp` | the result: plain structs with the defaults of garlic-lib at the fields |
| `parser.hpp`   | the function `parse()` and `ParseError`                                 |
| `parser.cpp`   | everything else of the parser                                           |
| `wallclock.hpp/.cpp` | `wallclockTriggers()`: when a wallclock fires (runtime)           |
| `expr.hpp/.cpp`      | `evaluateExpr()`: whether an `expr` is true (runtime)             |
| `engine.hpp/.cpp`    | `Engine`: plays a `Document`, events in, commands out             |

libxml2 is only used in `parser.cpp` and `expr.cpp`.

### Flow

```
parse(xml)                         libxml2 reads the text, checks the root element <smil>
└── Parser::parse                  head first: the body needs its placeholders
    ├── parseHead                  <head>
    │   ├── parseMeta              <meta name="title"> <meta http-equiv="Refresh">
    │   ├── parseMetadata          <metadata> … <subscription>
    │   ├── parseLayout            <layout>
    │   │   ├── parseRootLayout    <root-layout>
    │   │   └── parseRegion        <region>, one per region
    │   └── parseState             <state><data>: placeholders
    └── parseContainer             <body>, <seq>, <par>, <excl>
        ├── parseTiming            begin end dur repeatCount restart
        │   └── parseTimeList      begin/end lists, parseTimeCondition per value
        ├── parseEndSync           <par|excl endsync>
        ├── parseChildren          children of body, seq, par, priorityClass
        │   ├── parsePickNumber    <seq><metadata> as first child
        │   ├── parseContainer     nested <seq> <par> <excl>: recursion
        │   └── parseMedia         <img> <video> … one per medium
        │       ├── parseTiming
        │       └── parseParams    <param name value>
        └── parsePriorityClasses   children of an excl
            └── parsePriorityClass <priorityClass>, then parseChildren
```

Every function reads one element and fills one struct. Above each function in `parser.cpp` is the SMIL snippet it
reads and the garlic-lib class that did it before.

`Parser` is a class only because it counts the generated ids during one run. Everything without state is a free
function in an anonymous namespace, invisible outside `parser.cpp`.

### Helpers

garlic-lib used QDom and `QString`; these small functions replace them:

| Helper             | Replaces                         | Does                                                      |
|--------------------|----------------------------------|-----------------------------------------------------------|
| `attribute()`      | `QDomElement::attribute`         | attribute without namespace, `nullopt` if missing         |
| `readAttribute()`  | `if (hasAttribute) x = attribute`| overwrites a default only if the attribute exists         |
| `forEachChild()`   | `childNodes()` loop              | direct child elements, skips text and comments            |
| `descendants()`    | `elementsByTagName`              | all elements with this name at any depth                  |
| `toInt/toDouble()` | `QString::toInt/toFloat`         | leading number, `"1920px"` → 1920, 0 if none              |
| `toNumber()`       | `QString::toFloat`               | the whole value as number, otherwise 0 (time values)      |
| `relative()`       | `calculatePercentBasedOnRoot`    | `"50%"`, `"960px"`, `"960"` → 0..1                        |
| `parseClockValue()`| `ClockValue`                     | SMIL time value → milliseconds                            |
| `parseTimeCondition()` | `EnhancedTimer::parseOneValue` | one `begin`/`end` value → `TimeCondition`             |
| `parseWallclock()` | `WallClock`, `IsoDate`           | `wallclock(…)` → `Wallclock`                              |
| `mediaKind()`      | `ElementFactory`                 | which medium an element is                                |

### Example

```xml
<smil>
  <head>
    <layout><root-layout width="1920" height="1080"/>
            <region xml:id="left" width="50%"/></layout>
    <state><data><logo>http://hub/logo.png</logo></data></state>
  </head>
  <body>
    <img src="{logo}" region="left" dur="10s"><param name="logContentId" value="42"/></img>
    <video src="intro.mp4" region="left" repeatCount="2"/>
  </body>
</smil>
```

becomes

```
Document
├── head
│   ├── root_layout   1920 × 1080
│   ├── regions       [ left: top 0, left 0, width 0.5, height 1 ]
│   └── placeholders  { "{logo}": "http://hub/logo.png" }
└── body              Container Body, begin 0s
    ├── Media Image   src http://hub/logo.png, region left, dur Clock 10 s, log_content_id 42
    └── Media Video   src intro.mp4, region left, dur None, repeat_count 2
```

## Head

| SMIL                                   | `Head`          | Default                                    |
|----------------------------------------|-----------------|--------------------------------------------|
| `<meta name="title" content>`          | `title`         | `No Title`                                 |
| `<meta http-equiv="Refresh" content>`  | `refresh`       | 0 s = never look for a new index           |
| `<layout><root-layout>`                | `root_layout`   | 1366 × 768, background `black`             |
| `<layout><region>`                     | `regions`       | one region `screen` covering the screen    |
| `<metadata> … <subscription>`          | `subscriptions` | none                                       |
| `<state><data><name>path</name>`       | `placeholders`  | none; key is `{name}` like in `src="{name}"` |

- `refresh` is the raw value. The minimum of 60 s (garlic-lib: release builds only) is set by the index manager.
- `<root-layout>` is only read if there is exactly one.
- Region positions and sizes are 0..1 relative to the root layout: `50%` → 0.5, `960` or `960px` at a width of
  1920 → 0.5. So the frontend can scale them to any screen.
- Regions are sorted by `z-index` ascending, regions with the same `z-index` keep the order of the SMIL.
- Ids of regions, media and containers: `xml:id`, then `id`, otherwise `<tag>_<line>_<number>`. They are only used
  internally; the `contentId` of the play log comes from `<param name="logContentId">`.
- `<transition>` is ignored like in garlic-lib.

## Body

The body is a tree: `Document::body` is a `Container`, its `children` are `Node`s, and a `Node` is either a `Media`
or a `Container` (`std::variant`). There is no class per tag; the kind is an enum, the engine handles the
differences with a `switch`.

```cpp
for (const Node &node : document->body.children)
    if (const auto *media = std::get_if<Media>(&node))
        ...
```

### seq and par

| SMIL                                        | `Container`                 | Default                   |
|---------------------------------------------|-----------------------------|---------------------------|
| `<seq>`, `<par>`                            | `kind` `Seq`, `Par`         |                           |
| `id`, `xml:id`, `title`, `expr`, timing     | like media                  |                           |
| `<seq><metadata>` as first child            | `pick_number`               | none = all children in order |
| `<meta name="adapi:pickNumber" content>`    | `pick_number`               | 1 if missing, below 1 → 1 |
| `<par endsync>`                             | `endsync`, `endsync_id`     | `Last`                    |

- The surrounding container decides the defaults of its children: in a `seq` only the first value of a `begin`/`end`
  list counts, in a `par` the whole list.
- `pick_number` means: per run of the `seq` play this many random children (garlic-lib: `TShuffle`). The shuffling
  is done by the engine. `adapi:pickingAlgorithm` and `adapi:pickingBehavior` are not read; garlic-lib read them but
  always used "shuffle" and "pickN".
- `<metadata>` is never a child. Only as first child of a `seq` it switches on the random pick, even when empty.
- `endsync="first"` → `First`, `"last"` or missing → `Last`, any other value → `Element` with that id. If no child
  has the id, the `par` behaves like `Last` (garlic-lib compared the id and never matched).
- The body is played like a `seq`, but its children may have `begin` lists like in garlic-lib (`TBody` was not
  treated as `TSeq` when parsing).

### excl and priorityClass

The children of an `excl` are always `PriorityClass` containers, so the engine knows only one case. If the SMIL has
no `<priorityClass>`, all children of the `excl` form one with the defaults and a generated id
(`priorityClass_<line of the excl>_<number>`).

```
<excl>                                  excl
  <priorityClass peers="pause">         ├── priorityClass  peers Pause
    <img xml:id="a"/>                   │   └── a
  </priorityClass>                      └── priorityClass  defaults
  <priorityClass>                           └── b
    <img xml:id="b"/>
  </priorityClass>
</excl>
```

| Attribute | `Container` | Values        | Default | When the new element comes from … |
|-----------|-------------|---------------|---------|-----------------------------------|
| `peers`   | `peers`     | stop, pause, defer, never | stop  | the same priorityClass   |
| `higher`  | `higher`    | stop, pause   | pause   | a higher priorityClass            |
| `lower`   | `lower`     | defer, never  | defer   | a lower priorityClass             |

`Interrupt` says what happens with the playing element: `Stop` stops it, `Pause` pauses and resumes it afterwards,
`Defer` lets it finish and starts the new one afterwards, `Never` ignores the new one.

- The order of the SMIL is the priority: the first `priorityClass` is the highest.
- Invalid values become the default. A `priorityClass` has no timing, only `id` and `title`.
- Children of a `priorityClass` start by trigger: without `begin` it is `indefinite`. `begin` lists are allowed.
- `excl` has timing and `endsync` like `par`.
- Like garlic-lib: direct children next to `<priorityClass>` elements are ignored (no mixing), a `priorityClass`
  inside a `priorityClass` or outside an `excl` is ignored. Nested `excl` work recursively.
- Not read, like in garlic-lib: `pauseDisplay` (its validation was never called), `peer` and `weight` (only in some
  old test files).

### Media

| SMIL                                                       | `MediaKind` |
|------------------------------------------------------------|-------------|
| `<img>`, `<ref type="image/…">`                            | `Image`     |
| `<video>`, `<ref type="video/…">`                          | `Video`     |
| `<audio>`, `<ref type="audio/…">`                          | `Audio`     |
| `<text>`, `<ref type="text/…">`                            | `Web`       |
| `<ref type="application/widget">`                          | `Widget`    |
| `<ref src="adapi:…">` without `type`                       | `Command`   |
| `<brush color>`                                            | `Brush`     |
| `<prefetch>`                                               | `Prefetch`  |

Other elements (also `<ref>` with an unknown `type`) are not part of the tree, so they take no time. garlic-lib
created a `TUnknown` that was skipped like a missing medium (100 ms in a `seq`, an ending child in a `par`).

| Attribute / param                   | `Media`          | Note                                           |
|-------------------------------------|------------------|------------------------------------------------|
| `src`                               | `src`            | `{name}` replaced by the placeholder, unknown → empty; not for brush |
| `region`                            | `region`         | name or id of a region                         |
| `fit`, `mediaAlign`                 | `fit`, `media_align` | empty = default of the region              |
| `soundLevel`                        | `sound_level`    | audio and video only                           |
| `color`                             | `color`          | brush only                                     |
| `title`, `expr`                     | `title`, `expr`  | `expr` is evaluated with the triggers          |
| `<param name="logContentId">`       | `log_content_id` | `contentId` in the play log                    |
| `<param name="filename">`           | `filename`       |                                                |
| `<param name="cacheControl">`       | `cache_control`  | `onlyIfCached` (any case) → `OnlyIfCached`     |
| other `<param>` of a widget         | `query`          | `?name=value&…`, values percent-encoded like `QUrl::toPercentEncoding` |

### Timing

| Attribute     | `Timing`              | Default / values                                                   |
|---------------|-----------------------|--------------------------------------------------------------------|
| `begin`       | `begin`               | list separated by `;`; missing or unreadable: `0s`, in `excl`: `indefinite` |
| `end`         | `end`                 | list, empty = no end                                               |
| `dur`         | `dur`                 | `None` (missing), `Clock`, `Indefinite` (`indefinite` or empty), `Media` |
| `repeatCount` | `repeat_count`, `repeat_indefinite` | 1; `indefinite`; `2.5` → 2; below 1 → 1              |
| `restart`     | `restart`             | `Always` if missing; `always`, `never`, anything else `WhenNotActive` |
| `fill`, `fillDefault` | `fill`      | `Remove` if missing, see [fill](#fill)                             |

- Time values: `01:30:00.5`, `1:30`, `2h`, `1.5min`, `90s`, `500ms`, `90` (seconds). Offsets in `begin`/`end`
  may have a sign (`-2s`). Negative durations become 0. An unknown unit (`30d`) is 0 like in garlic-lib. Like
  garlic-lib one leading character that is no digit (and no `.`) is dropped, so a typo like `dur="´1s"` is 1 s.
- `begin` of a `seq` child, SMIL standard: "the only legal value for begin is a (single) non-negative offset value".
  Only the first value counts; wallclock, triggers, `indefinite` and negative offsets are not readable there and
  give the default `0s` (garlic-lib rejected only wallclock). The `end` of a `seq` child may use everything, also
  lists, triggers and wallclock. The body keeps `begin` lists like in garlic-lib.
- In a list with several values `indefinite` is ignored.
- `None` and `Indefinite` are different: garlic-lib skipped an image without `dur` and `end`, but showed an image
  with `dur="indefinite"` forever.

### fill

What stays on the screen when an element has ended. The parser resolves `fill` and `fillDefault` to one `Fill` per
element, so the engine knows only four values:

| `Fill`       | The last picture stays until                                                                   |
|--------------|------------------------------------------------------------------------------------------------|
| `Remove`     | nothing stays                                                                                  |
| `Freeze`     | the next element of the `seq` or `excl` begins, at the latest until the simple duration of the parent ends (in a `par` always until then) |
| `Hold`       | the simple duration of the parent ends, also in a `seq`                                        |
| `Transition` | the next medium starts in its region, also in the next run of a repeating parent; at the latest until the parent ends |

- `fill` missing or `default`: the `fillDefault` of the element itself or of the nearest container around it. None
  there either: `Remove`. SMIL has `auto` as default; the players always removed ended media, so this stays.
- `auto`: `Freeze` if the element has neither `dur`, `end` nor `repeatCount`, else `Remove`.
- On a container it says what happens to the pictures in it when it ends: those that still play are cut and frozen,
  those that are frozen already stay. With `Remove` all of them go, whatever their own `fill` is.
- `transition` counts on containers too (SMIL ignores it there), so `<body fillDefault="transition">` shows no gap
  between nested playlists either.
- Audio, commands and failed media have no picture and are always removed.

How the engine does it: a medium that ends asks `keepPicture()`. If its picture stays, it becomes a `Still` and the
player gets `FreezeMedia` instead of `StopMedia`. For the engine the medium has ended like any other one (play log,
triggers, `MediaSource::release()`); the list of stills only knows what is to be removed later. `elementBegun()`,
`regionTaken()`, the end of a run and the end of a container (`leaveStills()`) take stills out of it. Their `StopMedia`
come last in `poll()`, after the `StartMedia`:

```
freeze a | start b | stop a
```

So the player still has the old picture when the new medium comes. It removes the still image only when the new medium
in the region shows its first picture; that is what avoids the black flash.

### Transitions

```xml
<head><transition xml:id="fade" type="fade" dur="1s"/></head>
<body>
  <seq fillDefault="transition">
    <video src="a.mp4" transIn="fade"/>
    <video src="b.mp4" transIn="fade" transOut="fade"/>
  </seq>
</body>
```

The parser puts the `dur` of the `<transition>` (1 s if missing) into `Media::trans_in` and `trans_out`; 0 means none.
`transIn`/`transOut` may be a list (`star;fade`): the first one with a type and subtype from the table counts, as in
SMIL. If there is none, the first with a known type is played with the default subtype of that type (also SMIL), else
the first existing id as crossfade (SMIL: no transition).

| `<transition>`                                  | Played as                                                    |
|-------------------------------------------------|--------------------------------------------------------------|
| `type="fade"`, `subtype="fadeToColor"` or `"fadeFromColor"`, `fadeColor` (black if missing) | through a color: `transIn` out of it, `transOut` into it (`trans_in_color`, `trans_out_color`) |
| `type="barWipe"`, `subtype="leftToRight"` (default) or `"topToBottom"`, `direction="reverse"` for the other way | wipe: a straight edge goes over the region (`trans_in_wipe`, `trans_out_wipe`: `leftToRight`, `rightToLeft`, `topToBottom`, `bottomToTop`) |
| `type="irisWipe"`, `subtype="rectangle"` (default) or `"diamond"` | the new medium grows out of the center; reverse: the old one shrinks into it |
| `type="ellipseWipe"`, `subtype="circle"` (default), `"horizontal"` (twice as wide as high) or `"vertical"` (twice as high as wide) | the same with an ellipse |
| `type="barnDoorWipe"`, `subtype="vertical"` (default), `"horizontal"`, `"diagonalBottomLeft"` or `"diagonalTopLeft"` | the old medium opens from the middle line to both sides; the diagonals: from the line that begins in that corner; reverse: it closes from the sides |
| `type="diagonalWipe"`, `subtype="topLeft"` (default) or `"topRight"` | a slanted edge goes from that corner to the opposite one |
| `type="clockWipe"`, `subtype="clockwiseTwelve"` (default), `"clockwiseThree"`, `"clockwiseSix"`, `"clockwiseNine"` | like the hand of a clock from that hour; reverse: counterclockwise |
| `type="snakeWipe"`, `subtype="topLeftHorizontal"` (default), `"topLeftVertical"`, `"topLeftDiagonal"`, `"topRightDiagonal"`, `"bottomRightDiagonal"`, `"bottomLeftDiagonal"` | square after square, 8 on the short side of the region; reverse: the same way from its end |
| any other `type`                                | crossfade                                                    |

### Crossfade and wipe

The players fade or wipe, always with the still image of the ended medium, so one decoder is enough:

| Situation                                                | What fades                                                     |
|----------------------------------------------------------|----------------------------------------------------------------|
| the new medium has `transIn`, the old one a still image (`fill`, `transOut`) | the still image over the new medium, as long as `transIn` |
| only the old one has `transOut`                          | the still image over the new medium, as long as `transOut`     |
| nothing follows a medium with `transOut`                 | the still image to the background                              |
| the new medium has `transIn`, nothing lies before it     | the new medium from the background (Android: not a video, it cuts) |

- `transOut` starts when the medium has ended, not before as in SMIL: so nobody needs to know the end in advance
  (an unknown video length, a trigger, a container that cuts), and the picture stands still while it fades.
- For `transOut` the engine sends `FreezeMedia` also without `fill`, and the `StopMedia` in the same `poll()`.
- The fade starts with the first picture of the new medium, so its loading time does not shorten it.
- The wipes run in the same situations. Instead of getting transparent, the still image is cut off behind the edge, so
  it works over a running video, an image and a web page alike. The edge starts and stops gently.
- `borderWidth="300" borderColor="blend"` makes the edge soft: over 300 pixels (of the root layout) the old picture
  blends into the new one (`trans_in_border`, `trans_out_border`; `wipeEdge()` as share of the region for the players).
  Without them it is hard, the default of SMIL; a border in a color is not supported. With `snakeWipe` several squares
  blend at a time.
- All wipes but `barWipe` have type and subtype in `trans_in_wipe`, and `reverse` for `direction="reverse"`:
  `irisWipe diamond reverse`. `wipeMap()` (`wipe.hpp`) makes a small picture of them that says for each point when it
  changes;
  the SDL and the Android player scale it over the still image. The browser draws them as CSS masks, because a web page
  gives no picture there.

### Through a color

- `transOut` ends together with the medium, as in SMIL, so the next one does not begin hidden: the engine sends
  `FadeOutMedia` `trans_out` before the end. It knows the end from a `dur`; for a video without `dur` the player tells
  it with `mediaTimeLeft()`. With `repeatCount` it comes only in the last pass.
- An end nobody knew (a trigger, an `end`, a container that cuts): the player fades after the end, over the next medium.
- Then the color stays until the next medium has its first picture. If nothing follows, it goes with the `StopMedia`.
- `transIn` begins with the color, which goes with the first picture. A still image before it goes at once.
- The color covers the whole region.

### begin and end values

Each value of a `begin`/`end` list becomes one `TimeCondition` (`std::variant`). The type is found in the same order
as in garlic-lib; unreadable values are skipped.

| Value                                         | Type         | Fields                                  |
|-----------------------------------------------|--------------|-----------------------------------------|
| contains `indefinite`                         | `Indefinite` | only alone, in a list it is ignored     |
| `wallclock(…)`                                | `Wallclock`  | not in a `seq` (like garlic-lib)        |
| starts with `+`, `-` or a digit: `5s`, `-2s`  | `Offset`     | `value`                                 |
| `accesskey(a)+2s`                             | `AccessKey`  | `key` (a-z, 0-9, lower case), `offset`  |
| `notify(door_open)`                           | `Notify`     | `name`, `offset`                        |
| `img1.begin`, `img1.end-1s`                   | `SyncBase`   | `id`, `edge`, `offset`                  |
| `img1.beginEvent`, `.endEvent`, `.activateEvent`, `.click` | `Event` | `id`, `type`, `offset`         |

- The offset (`+2s`, `-500ms`) is looked for only after the symbol or after `)`, so ids and names may contain `-`
  and `.`: `my-img.v2.end` has the id `my-img.v2`.
- Who listens to whom is not part of the tree; the engine finds it from the ids.

### Wallclock

`wallclock([R[n]/]date[/period])`

| Part      | Format                                   | `Wallclock`                                            |
|-----------|------------------------------------------|--------------------------------------------------------|
| repeats   | `R` endless, `R5` five times, missing    | `repeats` -1, 5, 0                                     |
| date      | `yyyy-MM-dd`, optional `+wN`/`-wN`       | `start`: the next (`+`, also without sign) or previous (`-`) weekday N after/before the date; 1 = Monday … 7 = Sunday; the same weekday counts as a week later/earlier |
| time      | `THH`, `THH:mm`, `THH:mm:ss`, missing = 00:00 | added to `start`                                  |
| time only | `HH:mm`, `HH:mm:ss` without a date, e.g. `wallclock(17:22:30)`, also `R/17:00/P1D` | `time_only`: the time on the day the engine starts (SMIL WallTime); garlic-lib read it as an invalid date and it never fired |
| time zone | none = local time, `Z`, `+hh:mm`, `-hh:mm` | converted to local time                             |
| period    | `P1Y2M3W4DT5H6M7S`                       | `period`; weeks become days                            |

- `start` is a `std::chrono::local_seconds`: wall time without zone, no tz database needed (ESP32).
- Without a period there is no repeat (`repeats` 0, GitHub issue #31).
- An invalid date becomes 2000-01-01, an invalid time 00:00 like in garlic-lib.
- When the wallclock fires next is calculated at runtime, not by the parser.
- **On time**: the system time is read with its fraction of a second (`local_seconds` alone cut it off, so a wallclock
  came up to 1 s late). Both clocks are read once per `start()` and `poll()`, and the next occurrence after one that
  fired counts from the time that one was planned for: wallclocks with the same times stay due at exactly the same
  moment, so the document order decides between them in every repeat (`excl/bugs/3_hadi`, screen8). If the system
  time jumped by more than 1 s meanwhile (NTP, set by hand), the next one follows the clocks instead.

## Differences to garlic-lib

- Empty position values (`top=""`) keep the default; garlic-lib crashed (index −1).
- Numbers with a unit are read (`width="1920px"` → 1920); garlic-lib read 0.
- Generated ids have a running number instead of the column, libxml2 only knows the line.
- `std::stable_sort` for the regions; garlic-lib could swap regions with the same `z-index`.
- Subscription values are trimmed, so line breaks around the URL in `<action>` do no harm.
- The parser does not wait for background images. garlic-lib never reset this flag, so after one index with a
  background image every further index waited up to 10 s.
- `dur="500ms"` is 500 ms; garlic-lib read 0, because it checked the unit `s` before `ms`.
- Durations are `std::chrono::milliseconds`; garlic-lib used an `int` that overflowed at about 24 days.
- `repeatCount="2.5"` is 2; garlic-lib read 0 (once).
- `adapi:pickNumber` below 1 or unreadable is 1; garlic-lib picked nothing and the `seq` ended at once.
- A begin list with one readable value is valid (`5s;garbage`); garlic-lib only looked at the last value.
- Trigger offsets are split after the symbol; garlic-lib split at the first `+`/`-`, so `my-img.begin` and
  `notify(door-open)` broke.
- `wallclock(date/period)` without `R` works; garlic-lib accessed a missing third part and crashed.
- Wallclock times with a time zone (`Z`, `±hh:mm`) are converted; garlic-lib read them as 00:00.
- An empty `src=""` is allowed; garlic-lib crashed on the placeholder check.
- Not taken over: `zoom_factor`/`extra_js` (never set, dead code), `class`, `xml:lang`, `longdesc`, `alt` (never
  used).

## Runtime functions

The parser only reads. Two questions depend on the current time and are answered at runtime by pure functions: the
time is a parameter, there is no state, so they are tested without waiting.

### wallclockTriggers

```cpp
WallclockTriggers t = wallclockTriggers(wallclock, common::toLocalTime(clock.now()));
t.previous   // last time <= now, if there was one
t.next       // next time > now, if there is one left
```

garlic-lib: `WallClock::calculateCurrentTrigger`.

- Times: `start`, `start` + 1 period … `start` + `repeats` periods. `R5` means the start and 5 repeats (6 times);
  garlic-lib calculated one more. `repeats` -1 is endless, 0 only the start.
- Everything in local time, so a daily 08:00 stays 08:00 after a daylight saving change. The engine turns
  `next - toLocalTime(clock.now())` into a waiting time.
- `previous` is needed for elements that should already be playing: started at 08:00 with `dur="1h"`, the player
  starts at 08:20, so the element plays at once for the remaining 40 minutes. `previous == now` means "fire now".
- Months and years like Qt: the day is clamped to the end of the month (31.01. + `P1M` = 28.02.). Every time is
  calculated from `start`, so the clamping does not add up (the next one is 31.03. again).
- Short periods over a long time (`PT15S` since 2021) are calculated directly instead of adding period by period.

### evaluateExpr

```cpp
if (evaluateExpr(media.expr, ExprContext{clock.now(), config.uuid(), config.playerName()}))
    ... play
```

garlic-lib: `Expr` and `AdapiWrapper`. The functions are registered as real XPath functions in libxml2 (XPath 1.0),
not replaced as text:

| Function                               | Result                                     |
|----------------------------------------|--------------------------------------------|
| `adapi-date()`                         | local time `2026-10-28T08:00:00`           |
| `adapi-gmdate()`                       | UTC `2026-10-28T07:00:00Z`                 |
| `adapi-weekday()`, `adapi-gmweekday()` | 0 = Sunday … 6 = Saturday, local / UTC     |
| `compare(a, b)`, `adapi-compare(a, b)` | -1, 0, 1 like XPath 2.0 `fn:compare`       |
| `smil-playerId()`, `smil-playerName()` | from the `ExprContext`                     |

- An empty `expr` is true. Errors, unknown functions and results that are not boolean `true` (e.g. `"1"`) are false,
  like in garlic-lib. Errors are not printed.
- garlic-lib used `QXmlQuery` (XPath 2.0), but no other 2.0 function was used than `compare`. If one is needed
  later, it is registered by hand like `compare`.
- Fixed: `adapi-gmweekday()` returned the local weekday (garlic-lib replaced `adapi-weekday()` instead), and
  `smil-playerId()`/`smil-playerName()` were replaced by an empty string, so expressions with them were always false.

## Engine

The engine plays a `Document`. It decides **what** plays when and where; the player decides **how** (widget,
decoder, WebView). Events go in, commands come out. No timers, no threads: the host calls `poll()`.

```cpp
Engine engine(document, clock, media_source, logger, {uuid, player_name});
engine.start();
while (running)
{
    for (const Command &command : engine.poll())
        std::visit(player, command);               // StartMedia, FreezeMedia, StopMedia, RepeatMedia …
    sleepUntil(engine.nextDeadline());             // or until the player reports something
}
// from the player: engine.mediaFinished(id), engine.mediaFailed(id, error, reason)
```

The `Document` must live as long as the engine; `StartMedia::media` points into it. For a new index the index
manager parses it first and swaps document and engine only if it is valid; a broken index leaves the old one playing.

### Player interface

| Engine → player | Meaning                                                                      |
|-----------------|------------------------------------------------------------------------------|
| `StartMedia`    | show instance `id`: `media` (kind, fit, soundLevel …), `source`, `regions`   |
| `FreezeMedia`   | [fill](#fill): instance `id` has ended; keep its last picture as a still image until its `StopMedia` and free the rest (decoder, web page, file). Also for a video that has not ended but was interrupted, see [max_videos](#limit-of-videos-max_videos) |
| `FadeOutMedia`  | [transOut](#transitions) `fadeToColor`: instance `id` ends in `trans_out`; fade it into the color while it plays |
| `StopMedia`     | remove instance `id`                                                         |
| `RepeatMedia`   | `repeatCount`: play instance `id` again from the beginning (video, audio); an image just stays |
| `PauseMedia`, `ResumeMedia` | `excl`: an element is paused by another one and resumed later     |

| Player → engine        | When                                                                  |
|------------------------|-----------------------------------------------------------------------|
| `mediaFinished(id)`    | a video or audio ended by itself                                      |
| `mediaTimeLeft(id, left)` | a video shows its first picture and ends by itself in this time; only needed for `transOut` `fadeToColor` |
| `mediaFailed(id, error, reason)` | a medium could not be played; an event of IAdea by `MediaError` (source `MediaPlayer`, type error: `contentId`, `resourceURI`, `errorMessage` = reason): `NotAvailable` `MEDIA_NOT_AVAILABLE` (the file is gone), `Open` `MEDIA_OPEN_ERROR` (it does not start; also an unknown command), `Playback` `MEDIA_PLAYBACK_ERROR` (it stops while playing). Once an hour per event and `src` while it keeps failing, so every hourly upload of the event log shows it (a new engine, i.e. a new index version or a restart, reports at once) |
| `elementActivated(id)` | touch or click on a medium: `id.activateEvent`, `id.click`            |
| `accessKey(key)`       | a key was pressed: `accesskey(…)`                                     |
| `notify(name)`         | notification from outside (REST API `/v2/task`): `notify(…)`          |

`plannedEnd(id)` gives when a playing instance ends by its own `dur` or `end`, the earlier one; nothing if neither
plans a time (a video without dur, an end with a trigger) or it does not play. The ends of its containers do not count,
as in garlic-lib (`determineNextEndTime`). The player needs it for the deep standby of `adapi:blankScreen`.

- `InstanceId` is a running number per start, the basis for transitions later (two instances in one region).
- `source` is ready to use: local path from the cache, the URL of uncachable media, widgets with their query. A brush
  has no source.
- `regions` are indexes into `head.regions`: all regions whose `regionName` (or `id` without `regionName`) is the
  `region` of the medium, like the old player. Unknown region: the first one (lowest `z-index`); the old player
  took the alphabetically first id.
- The play log is written by the engine: one entry per instance with `logContentId`, from start to stop. Failed
  media get none.
- An instance that starts and stops within the same `poll()` (e.g. displaced at once in an `excl`) is never handed
  to the player: both commands are dropped and there is no play log entry. A pause or resume followed by a stop in
  the same `poll()` is dropped in favour of the stop.

### MediaSource

The engine asks the cache through this interface (garlic-lib: `MediaManager`), without knowing the downloader:
`resolve(media)` gives the local path or URL, `nullopt` skips the element; `prefetch(media)` only downloads;
`release(media)` tells that an instance which got its source from `resolve()` has ended (every successful `resolve()`
gets one `release()`, also when the instance is displaced or deferred in an `excl`), so an updated file may replace
it now. `cacheControl` is the business of the implementation; the real one is `content::MediaManager`.

### How it works

```
Document (parser, unchanged)       Runtime per node (engine)
body ──────────────────────────►   Active, run started at 0 s, next child 2
├── img a ─────────────────────►   Ended
└── video v ───────────────────►   Active, instance #2
Schedule: [ 10 s: v SimpleEnd ] …
```

- Every node has a small `Runtime`: state (Idle, Waiting, Active, Ended), remaining repeats, the instance of a medium, the
  next child of a container. The tree stays unchanged.
- One schedule (a heap in a `std::vector`: time → node → event) replaces all QTimers of garlic-lib. `poll()` works off what is
  due and collects the commands. Events of a node that has ended since are ignored (generation counter).
- Calls of the player (`mediaFinished` …) only change the state; their commands come with the next `poll()`.
- **No drift**: times that follow from an event (end after `dur`, `skip_delay`, begin offsets, syncbase triggers)
  count from the time the event was planned for, not from when `poll()` handled it. Every `poll()` comes a few
  milliseconds late; counted from "now" these delays added up (garlic-lib's QTimers did that), so an interval ended
  just after a begin of the same time and `restart="whenNotActive"` ignored that begin (`par/8_multi_begin_restart`).
  If `poll()` comes more than `catch_up_limit` (500 ms) late, e.g. after a standby or a hang, the times count from now:
  nothing is caught up in a burst. The end reported by the player (`dur="media"`) is real time anyway.

### Rules for media (garlic-lib: `prepareDurationTimers`, `finishIntrinsicDuration`, `finishedSimpleDuration`)

- Image, text, widget, brush, command: need `dur` with a time or `indefinite`, or an `end`; without (`dur`
  missing, `0s`, `media` and no `end`) they are skipped. With only an `end` they play until it.
- Video and audio: without `dur` until the player reports the end; with `dur` the `dur` decides, an earlier end is
  ignored (and a later one too).
- `mediaFailed` is like an early end: with `dur` the time still runs ("4s nothing" in `body/simple.smil`), without
  `dur` the next element follows at once.
- Media the `MediaSource` does not have are skipped; `prefetch` is downloaded and skipped.
- Skipped like in garlic-lib (`skipElement`): nothing is shown, the element ends after `skip_delay` (100 ms) like a
  normal one. So skipped images show as a short black gap ("black" in `seq/2_without_dur.smil`), they count as ended
  (e.g. for `endsync="first"`), and a repeating container of skipped elements tries again every 100 ms instead of
  looping without time; it starts by itself when the downloads are done.
- `repeatCount` plays the instance again (`RepeatMedia`), the play log has one entry for all repeats.

### Rules for seq and par (garlic-lib: `TSeq`, `TPar`)

| Container `dur` | End of a run                                                                        |
|-----------------|-------------------------------------------------------------------------------------|
| missing         | when the children are through: `seq` after the last, `par` by `endsync`             |
| `10s`           | after exactly 10 s: earlier children leave it empty, longer ones are cut            |
| `indefinite`    | never by itself                                                                     |

Then `repeatCount` decides: a new run or the end.

- Body and `seq` play their children one after another, `par` starts all at once.
- `par` with `endsync`: `last` when all children have ended, `first` when the first ends (the others are stopped),
  `<id>` when this child ends. Ignored if the `par` has a `dur`.
- A skipped child ends after 100 ms like any other, so it can trigger `endsync="first"` (like garlic-lib).
- Skipped: `dur="0s"`, `dur="media"`, empty without `dur` - unless the container has an `end`. An empty container
  with `dur` or `end` is a pause of that length. An `excl` is empty if its priorityClasses have no elements
  (garlic-lib waited forever for an empty `excl`).
- A container cut by its `dur` stops everything in it before the next run starts clean. garlic-lib started the next
  run while the old children kept playing.
- `pickNumber` N: the children are shuffled once per engine (garlic-lib: once when parsing, the engine is new for every
  index). Every run takes the next N of this fixed order; at the end it starts again from the front in the same
  order. This is deliberate: every round has the same order. The random generator (`std::mt19937`) gets
  `EngineConfig::random_seed`; the host passes a random value, tests a fixed one. The shuffle is an own
  Fisher-Yates, because `std::shuffle` gives a different order on every standard library.

### Lifecycle of an element: begin, end, restart, expr (garlic-lib: `BaseTimings`, `BeginTimer`, `EndTimer`)

```
activated ──► Waiting ──(begin time)──► Active ──(dur / end of medium / skipped)──► Waiting ──► … ──► Ended
                 ▲                                                                     │
                 └──────────────── begin times still to come (list) ◄─────────────────┘
```

- **Activation**: `begin` and `end` count from the moment the parent activates the element: a `par` (and the body)
  at the start of its run, a `seq` when the previous child has ended.
- **begin**: `0s` starts now, `5s` in 5 s. `-2s` means "began 2 s ago": the element starts now for the rest of its
  `dur`, if there is a rest (`dur` longer than 2 s, `indefinite` or `media`); without `dur` it does not start (like
  garlic-lib). `indefinite` waits for a trigger.
- **Intervals**: every begin starts an interval, a medium gets a new instance per interval (new `StartMedia`, own play
  log entry). `repeatCount` repeats within the interval (`RepeatMedia`, same instance), as in the SMIL standard.
  `repeatCount` is ignored while begin times are still to come (garlic-lib: `!isBeginTimerActive()`).
- **Waiting**: after an interval an element with begin times to come waits for them. A `par` with `endsync="last"`
  waits for such children too; `endsync="first"` and `"<id>"` react to the end of every interval. A `seq` goes on
  only when its child has ended.
- **end**: counts from the activation like `begin`, also while the element still waits. It cuts the interval, but
  does not extend it: if the `dur` is over earlier, the element ends then. When the end time comes, the element ends
  for this activation; later begin times are void. `end` before `begin` and `end="0s"` mean it is never shown.
- **restart** when a begin time comes:

  | `restart`               | element plays                    | element does not play                         |
  |-------------------------|----------------------------------|-----------------------------------------------|
  | `always` (default)      | ends the interval, starts a new  | starts                                        |
  | `whenNotActive`         | ignores the begin                | starts                                        |
  | `never`                 | ignores the begin                | only the first start of the activation        |

- **expr** is evaluated at every start (`evaluateExpr` with `ExprContext` from the clock and `EngineConfig`); false
  skips the element (100 ms). With later begin times it is checked again then.
- **Starts now** (`begin="0s"`, a begin in the past) also go through the schedule, in the same `poll()`. So all
  children of a `par` are activated before the first one starts and none misses its begin trigger
  (`par/trigger/1_syncbase.smil`: `begin="video0001.begin"`).
- **end lists**: an end time voids later begin times only if no further end can come - no end time left and no
  trigger in the end list (standard: `getNextInterval`). `begin="0s;10s" end="5s;20s"` plays 0–5 s and 10–20 s;
  `end="2s;accesskey(e)"` leaves the end open, so a later begin still starts.
- **Same time**: an interval that ends at the moment of the next begin ends first (`par/8`: `whenNotActive` with
  begin 6 s and 11 s and a run of 5 s plays three times).
- **Begin in the past** (negative offset, a wallclock that has passed), garlic-lib: `BeginTimer::mustStartImmediately`:
  - with an end time (offset or wallclock): the element starts now if no end came after that begin, the interval runs
    from the begin to the next end (SMIL standard). A `dur` with a time must not be over either. Example: a daily
    window `begin="wallclock(R/…T00:00:00/P1D)" end="wallclock(R/…T23:59:59/P1D)"` started at noon plays at once,
    not only the next day (`par/trigger/3_changes`, `excl/complex/2_signapp`).
  - without: only for the rest of its `dur` (`allowByDurTimer`); without `dur` it waits for the next begin.
  - The children of a container start from their beginning, like garlic-lib; the standard would enter its timeline
    at the time elapsed since the begin.
- An element that can never start (only begin times in the past without rest, no `end`, no trigger) is skipped.
  garlic-lib left it waiting forever, so a `seq` behind it stopped.

### excl and priorityClass (garlic-lib: `TExcl`, `determineContinue`, `PriorityQueue`)

An `excl` activates the elements of all its priorityClasses at once like a `par`, but only **one** plays. Its
elements start by their `begin` (without `begin` it is `indefinite`: a trigger). When an element wants to start while
another plays, the priorityClass of the **playing** one decides: `peers` if the new one is in the same class,
`higher` if it is in a higher class (further up in the SMIL), `lower` if in a lower one.

| Value   | Playing element                          | New element                                    |
|---------|------------------------------------------|------------------------------------------------|
| `stop`  | is stopped                               | starts                                         |
| `pause` | is frozen and queued                     | starts                                         |
| `defer` | plays on                                 | is queued                                      |
| `never` | plays on                                 | is ignored like a begin ignored by `restart`   |

- When the playing element ends, the next comes from the queue: the highest class first, within a class the last
  queued (a stack). A paused element resumes with its rest, a deferred one starts anew with its full `dur` (and its
  `expr` is checked again).
- Pausing freezes the element with everything in it: its media get `PauseMedia`, its `dur` times stop and keep
  their rest. Its `begin` and `end` times go on counting like in garlic-lib ("pause in enhancedTimer do not stop
  counting"), but fire only at the resume, at once if they are due by then. So a paused image whose `end` passed is
  never shown again (`excl/peers/2_pause.smil`: "5" only).
- A stopped element ended by a priority rule is no normal end: it neither starts the queue nor triggers `endsync`
  (garlic-lib: "not to jump to next").
- Skipped elements (missing medium, `expr` false) displace nobody: the checks come before the priority rules.
- A priorityClass has no timing; it ends when all its elements have ended. The `excl` ends like a `par` when all
  classes are through (the queue is empty then); `endsync` reacts to the elements, `dur`, `end` and `repeatCount`
  work like for a `par`.

### Limit of videos (max_videos)

Many devices have only one or a few video decoders. `EngineConfig::max_videos` says how many videos may play at the same
time, 0 = no limit. The value comes from `video/max_videos` of the ini ([configuration](configuration.md)), else from
the frontend: Android 1, sdl 4, js no limit.

When a video starts and there are too many, `makeRoom()` interrupts the one that plays the longest, before the new one
starts. Example with a limit of 1, `b` starts in another region while `a` plays:

```
start a | freeze a | start b | stop b | stop a | start (what follows a)
```

- The interrupted video gets `FreezeMedia`: the player keeps its last picture and frees the decoder, as for `fill`. For
  the engine the element goes on, so its `dur`, `end` and triggers count as before.
- It ends with its `dur` or `end`; without `dur` at the latest when the video that interrupted it has ended. It is not
  resumed, its region goes on with the next element.
- `repeatCount`: the next pass starts the video anew (new instance), because its decoder is gone. That may interrupt
  another video.
- `excl`: a paused video holds its decoder and counts too. If it was interrupted, it gets no `ResumeMedia`; without
  `dur` it ends when it is its turn again and the other video has ended.
- Two videos that start in the same `poll()`: the player gets only the later one. The region of the other one stays
  empty, because there is no picture yet.
- A video in several regions counts once per region, the players open it for each. If it alone needs more than the
  limit, it plays anyway.
- Only videos count, no audio and no videos in web pages.
- The play log has the interrupted video until its interruption; one the player never got is not in it.
- Two regions with videos in a loop take turns with a limit of 1, and the waiting one is mostly empty. With three of
  them one may never get its turn.

### Triggers (garlic-lib: `ElementsContainer::distributeTriggers`, `BodyParser::fireTrigger`, `EnhancedTimer`)

| Trigger                              | Fired when                                                         |
|--------------------------------------|--------------------------------------------------------------------|
| `id.begin`, `id.beginEvent`          | element `id` begins an interval (not at `repeatCount`: standard)   |
| `id.end`, `id.endEvent`              | an interval of `id` ends, also when it is cut or displaced         |
| `id.activateEvent`, `id.click`       | `elementActivated(instance)` from the player                       |
| `accesskey(a)`                       | `accessKey('a')` from the player (upper case counts too)           |
| `notify(name)`                       | `notify("name")`, e.g. from the REST API                           |
| `wallclock(…)`                       | the time comes (`wallclockTriggers` with `toLocalTime(clock.now())`) |

- The listeners are collected once when the engine is created. **Every** listener reacts; garlic-lib had only one
  element per key and notify name (the last one), and a key that began something did not end anything.
- A trigger is never carried out directly: it plans a begin or end time at now + offset for its listener, handled
  like every other one (`restart`, `excl` rules, `expr`). So there is no recursion, and calls of the player take
  effect with the next `poll()`.
- Only elements that are activated (waiting or playing) in a playing parent react (garlic-lib: "only active
  elements!").
- A negative offset (`accesskey(a)-1s`) means "began that long ago": the element starts now for the rest of its
  `dur`, if there is one (standard; garlic-lib never fired it, a QTimer cannot have a negative time).
- Containers fire their begin triggers too; garlic-lib did it only for containers with a `dur`.
- **Wallclock**: the next time is planned when the element is activated and after every time it fires; a past time
  counts like a negative begin (rest of `dur`). A repeating wallclock keeps begin times coming, so `repeatCount` is
  ignored (garlic-lib). Every wallclock event remembers the time it stands for, so the next one comes after it even
  if the event fired a little early compared to the system time. A wallclock in `end` plans only its next time.


## Decisions

Most rules above say where they come from (garlic-lib, the SMIL standard or a fix). These are the decisions behind
the structure, and the behaviour decisions that were taken explicitly.

**Structure**

- **Parser and engine are separate.** In garlic-lib every element parsed itself and played itself, with its own
  `QTimer`s and signals to other elements. Now the parser only reads, so it is tested without any timing, and the
  engine only plays, so it is tested without XML. The price is two structures, the tree and the runtime state. It also
  keeps the door open for another signage format: a second parser would build the same tree, as long as no libxml2 or
  SMIL details (raw attribute texts) end up in it.
- **Exactly what garlic-lib could, nothing more.** The behaviour of the old code is rebuilt element by element, not
  invented anew; garlic-lib had become stable in the field over years. New SMIL features (`switch`, transitions,
  animations) come later; `switch` would be another `ContainerKind`.
- **No signals.** The parser is a function (text in, tree or error out); the engine takes method calls and returns a
  list of commands per `poll()`. Java, JS and the ESP32 have no Qt signals anyway; the frontend handles the commands in
  one `switch`.
- **No class per tag.** Few structs with a kind enum, behaviour in the engine with a `switch` per kind. A new tag is an
  enum value and some cases, and the compiler warns at every `switch` where the case is missing.
- **`parse()` is a free function**: no state survives the call; the class `Parser` in `parser.cpp` only counts the
  generated ids.
- **One schedule instead of many timers.** garlic-lib's timers and signals ran in an order that depended on the event
  loop, which made errors hard to follow and hard to reproduce. One schedule on the `Clock` gives one clear order, and
  scenario tests run hours of playlist in milliseconds, the same every time.
- **The engine controls the player.** The player gets complete commands (path or URL, regions, fit, volume) and only
  reports what it observes (end, error, input). The play log is written by the engine, because it knows when an
  instance starts and ends.
- **Commands are about instances, not regions**, and the commands are a `std::variant`. For transitions later two
  instances play in one region for a moment, and animations become another command type.
- **The engine keeps a pointer to the document, no copy**: a copy would double the memory of the tree on the ESP32.
  The index manager swaps document and engine together.
- **`RepeatMedia`** instead of stop and start for `repeatCount`: a stop and start would make an image flicker.
- **`mediaFailed` is an early end**, so an element with `dur` keeps its time ("4s nothing" in `body/simple.smil`).
- **Own Fisher-Yates with `std::mt19937`**, because `std::shuffle` gives a different order with every standard library,
  and the scenario tests with a fixed seed must be the same on every platform.
- **`expr` with libxml2 and registered functions** instead of the string replacement with `QXmlQuery`; no `smil-cache`
  (the player caches anyway, it only appeared at a `<prefetch>` of a SignApp template). Another XPath 2.0 function is
  registered by hand if it is ever needed.
- **libxml2 2.9 to 2.15**: `xmlXPathSetErrorHandler` exists from 2.13 on; before, the error callback is set directly
  (Trixie has 2.9). The callback takes a `const xmlError *` from 2.12 on.

**Behaviour, decided explicitly**

| Question                                              | Decision                                   |
|-------------------------------------------------------|--------------------------------------------|
| `pickNumber`: shuffle every round or once?            | once per engine, then the same order: deliberate in garlic-lib |
| skipped elements                                      | 100 ms like garlic-lib (`skipElement`), they count as ended |
| `pickNumber="0"`                                      | must not exist, read as 1                  |
| unknown elements (`TUnknown`, 100 ms in garlic-lib)   | left out of the tree, take no time         |
| container cut by its `dur`, then repeated             | stop everything, start clean               |
| `restart`                                             | new instance per interval (standard), `repeatCount` keeps the instance |
| `end` before later begin times, negative `begin` with positive `end`, `begin="0s"` with negative `end` | SMIL standard |
| `never` in an `excl`                                  | like a begin ignored by `restart`; garlic-lib let the `dur` run invisibly |
| start and stop in the same `poll()`                   | not handed to the player, no play log      |
| times after an event                                  | from the planned time, from now if more than 500 ms late; garlic-lib's QTimers drifted |
| several listeners of one trigger, `repeatCount` and begin triggers, negative trigger offsets | SMIL standard |
| triggers and wallclock at `seq` children              | SMIL standard: only one non-negative offset as `begin` |
| background images                                     | no waiting (standard)                      |
| wallclock with time zone                              | converted to local time                    |
| `R5`                                                  | start and 5 repeats                        |

## When something goes wrong

- **A broken index**: `parse()` returns the line and the message of libxml2; the index manager writes
  `SMIL_OPEN_ERROR` with both and leaves the old index playing.
- **An element that never plays**: `expr` is false (errors and unknown functions are false and are not logged), the
  medium is not in the cache yet (skipped, tried again in the next run), a trigger or wallclock at a `seq` child (read
  as `0s`), or the begin times are all in the past without rest of `dur`.
- **An `expr` in question**: test it in `tests/smil/test_expr.cpp` with a fixed `ExprContext` (time, player id and
  name). The examples of the documentation are there as tests; an unescaped `<` in the attribute is broken XML, it has
  to be written as `&lt;`.
- **Wrong timing**: rebuild the case as a scenario. `tests/smil/engine_runner.hpp` runs the engine on the `FakeClock`,
  plays the ends of videos and failed media and writes a time line like
  `0s start img_begin | 1s stop img_begin | …`. The test files are in `tests/data/smil`; most say in a comment what
  should happen.
- **Sensitive spots in `engine.cpp`**: the two counters `activation` (makes the begin and end times of an activation
  void) and `generation` (makes the `dur` times of an interval void), and the schedule as an own heap, so the events of
  a paused subtree can be taken out and planned again with their rest.
- Tests: `test_head.cpp`, `test_media.cpp`, `test_containers.cpp`, `test_excl.cpp`, `test_triggers.cpp` (parser),
  `test_wallclock.cpp`, `test_expr.cpp` (runtime functions), `test_engine*.cpp` (engine scenarios).
