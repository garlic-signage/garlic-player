// garlic-player in the browser. The core runs as WebAssembly (garlic-core.js, bindings.cpp); the page only shows:
// it polls the core, hands the events to the stage and reports what only it knows (end of a video, a file that cannot
// be played, a click, a key). The same behaviour as the SDL and Android players: menu with ten fast clicks or holding
// 10 s, settings, information, shortcuts.
//
// URL parameters: index=<SMIL index> (like SMIL_INDEX on the command line), storage=memory (no IndexedDB: the cache
// is gone with the page), uuid=<uuid>&name=<player name> (the player plays as that one and gets its playlist),
// preview=1 (preview in garlic-hub: the core sends nothing, no menu, of the keys only the information).

import createGarlicCore from './garlic-core.js';
import { DebugDialog, Menu, SettingsDialog } from './dialogs.js';
import { Stage } from './stage.js';
import { Storage } from './storage.js';

const ROOT = '/garlic'; // configuration, cache and logs in the file system of the core

class GarlicPlayer {
    #params = new URLSearchParams(location.search);
    #preview = this.#params.get('preview') === '1'; // preview in garlic-hub: no menu, of the keys only the information
    #storage = null;
    #player = null; // Player of bindings.cpp
    #stage = null;
    #menu = null;
    #settings = null;
    #debug = null;
    #timer = null;
    #stopped = false;

    async run() {
        const core = await createGarlicCore();
        this.#storage = new Storage(core, ROOT, this.#params.get('storage') !== 'memory');
        await this.#storage.open();
        const uuid = this.#params.get('uuid');
        if (uuid) {
            const name = this.#params.get('name') ?? '';
            this.#storage.presetConfig(uuid, name);
            document.title = `garlic-player preview: ${name || uuid}`;
        }

        this.#player = new core.Player({
            root: ROOT,
            index: this.#indexFromUrl(),
            seed: crypto.getRandomValues(new Uint32Array(1))[0],
            preview: this.#preview, // the core sends no reports and fetches no tasks
        });
        const error = this.#player.start();
        this.#stage = new Stage(document.getElementById('stage'), this.#storage, {
            finished: (id) => this.#call(() => this.#player.mediaFinished(id)),
            timeLeft: (id, ms) => this.#call(() => this.#player.mediaTimeLeft(id, ms)),
            failed: (id, error, reason) => this.#call(() => this.#player.mediaFailed(id, error, reason ?? '')),
            activated: (id) => this.#call(() => this.#player.activated(id)),
        });
        if (error !== '') {
            this.#stopped = true;
            this.#stage.showMessage(`garlic-player cannot start: ${error}`);
            return;
        }

        this.#storage.sync(); // the configuration with an index from the URL, at once and not only after 10 s
        this.#tellDisplayMode();
        window.addEventListener('resize', () => this.#tellDisplayMode());
        this.#createDialogs();
        document.addEventListener('keydown', (event) => this.#keyPressed(event));
        document.addEventListener('fullscreenchange', () => this.#updateCursor());

        // without an index nothing can be played: the settings first, cancelled ends the player (garlic-lib)
        if (this.#player.indexUri() === '')
            this.#settings.open(true);
        this.#tick();
    }

    /// The index of the URL. In garlic-hub only one of the own origin: a link with a foreign index would run its widgets
    /// and web pages in the origin of the hub, with the session of whoever opens it. scripts/player-builds/wasm.sh marks
    /// the copy for the hub with <meta name="garlic-index-origin" content="same">. Refused, the settings ask (garlic-lib).
    #indexFromUrl() {
        const index = this.#params.get('index') ?? '';
        if (index === '' || document.querySelector('meta[name="garlic-index-origin"]')?.content !== 'same')
            return index;
        try {
            return new URL(index, location.href).origin === location.origin ? index : '';
        } catch {
            return '';
        }
    }

    /// The screen in device pixels, for hdmiOutput of the reports; the browser does not tell the refresh rate
    #tellDisplayMode() {
        const ratio = window.devicePixelRatio || 1;
        this.#call(() => this.#player.setDisplayMode(Math.round(screen.width * ratio), Math.round(screen.height * ratio), 0));
    }

    #createDialogs() {
        const changed = () => this.#updateCursor();
        this.#settings = new SettingsDialog(document.getElementById('settings'), this.#player, {
            stored: () => {
                this.#poke();
                this.#storage.sync();
            },
            cancelledAtStart: () => this.#quit(),
            changed,
        });
        this.#debug = new DebugDialog(document.getElementById('debug'), this.#player, {
            playing: () => this.#stage.playing(),
            changed,
        });
        if (this.#preview)
            return;
        this.#menu = new Menu(document.getElementById('menu'), {
            settings: () => this.#settings.open(),
            debug: () => this.#debug.open(),
            exit: () => this.#quit(),
            changed,
        }, () => this.#settings.isOpen || this.#debug.isOpen);
    }

    // ------------------------------------------------------------------ loop

    /// poll() of the core, then the next one when the core needs it (at once after input)
    #tick() {
        this.#timer = null;
        if (this.#stopped)
            return;
        for (const event of this.#player.poll())
            this.#handle(event);
        this.#stage?.settle(); // after all of them: a still image waits for a medium that starts in the same poll
        const next = this.#player.msUntilNext();
        if (next >= 0)
            this.#schedule(next);
    }

    #schedule(ms) {
        if (this.#stopped)
            return;
        clearTimeout(this.#timer);
        this.#timer = setTimeout(() => this.#tick(), ms);
    }

    /// after a call into the core: its answer comes with the next poll()
    #poke() {
        this.#schedule(0);
    }

    #call(action) {
        action();
        this.#poke();
    }

    #handle(event) {
        switch (event.type) {
        // no cache API for the page; the core restarts the player through the supervisor (none in the browser)
        case 'clearCaches': this.#call(() => this.#player.cachesCleared()); break;
        // the browser cannot take a picture of the screen: the core answers without one
        case 'screenshot': this.#call(() => this.#player.screenshotTaken(event.path)); break;
        // master volume and brightness are for a supervisor, the browser has none
        case 'deviceSettings': break;
        case 'screenPower': console.info('hardware/display: no supervisor in a browser, the screen stays as it is'); break;
        case 'layout':
            // as preview in an overlay of garlic-hub: the page around gets the size of the layout for its proportions
            if (window.parent !== window)
                window.parent.postMessage({ type: 'garlic-preview-layout', width: event.rootWidth, height: event.rootHeight }, location.origin);
            this.#stage.handle(event);
            break;
        default: this.#stage.handle(event);
        }
    }

    // ------------------------------------------------------------------ keys, cursor, end

    #keyPressed(event) {
        if (event.ctrlKey && !event.altKey && !event.metaKey) {
            const actions = this.#preview ? { d: () => this.#debug.open() } : {
                f: () => this.#toggleFullScreen(),
                b: () => this.#toggleFullScreen(), // over all screens is not possible in the browser
                s: () => this.#settings.open(),
                d: () => this.#debug.open(),
                q: () => this.#quit(),
            };
            const action = actions[event.key.toLowerCase()];
            if (action) {
                event.preventDefault();
                if (!this.#settings.isOpen && !this.#debug.isOpen)
                    action();
            }
            return;
        }
        // every other key is an accesskey for the SMIL
        if (!this.#dialogOpen() && !event.altKey && !event.metaKey && event.key.length === 1)
            this.#call(() => this.#player.accessKey(event.key));
    }

    #dialogOpen() {
        return this.#settings.isOpen || this.#debug.isOpen || (this.#menu?.isOpen ?? false);
    }

    #toggleFullScreen() {
        if (document.fullscreenElement)
            document.exitFullscreen();
        else
            document.documentElement.requestFullscreen().catch((error) => console.warn('no full screen:', error.message));
    }

    /// hidden in full screen, shown for the menu and the dialogs
    #updateCursor() {
        document.body.classList.toggle('hide-cursor', document.fullscreenElement !== null && !this.#dialogOpen());
    }

    #quit() {
        if (this.#stopped)
            return;
        this.#player.stop();
        this.#tick(); // the StopMedia of the stop
        this.#stopped = true;
        clearTimeout(this.#timer);
        this.#storage.sync().then(() => {
            this.#stage.showMessage('garlic-player stopped');
            window.close(); // only works for a window opened by a script
        });
    }
}

new GarlicPlayer().run();
