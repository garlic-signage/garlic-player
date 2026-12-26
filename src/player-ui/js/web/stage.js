// What the player shows: the regions of the current layout and the media in them. The timing is the business of the
// core; a medium only shows itself and reports what only the page knows (the end of a video, a file that cannot be
// played, a click) through the callbacks {finished, timeLeft, failed, activated}.
//
// fill: a frozen medium stays as still image (freeze). It lies over the next medium until that one shows its first
// picture, so there is no black flash between them; only then the still image goes, even if its stop came before.
// transIn, transOut: it does not go at once then, but fades out over the next medium or to the background. With a color
// (fadeToColor, fadeFromColor) an area of that color over the medium, its tint, fades in or out instead.

import { Storage } from './storage.js';

const REPEAT = { repeatx: 'repeat-x', repeaty: 'repeat-y', norepeat: 'no-repeat' };

/// Why a medium failed, smil::MediaError of the core: MEDIA_NOT_AVAILABLE, MEDIA_OPEN_ERROR, MEDIA_PLAYBACK_ERROR
const MEDIA_ERROR = { notAvailable: 0, open: 1, playback: 2 };

/// fit of SMIL → object-fit; meetBest is meet, but never larger than the original
const IMAGE_FIT = { fill: 'fill', meet: 'contain', meetbest: 'scale-down', slice: 'cover' };

/// One medium in one region, from StartMedia to StopMedia.
/// barWipe: the element cut off completely when the edge has gone all the way
const WIPED = {
    leftToRight: 'inset(0 0 0 100%)', rightToLeft: 'inset(0 100% 0 0)',
    topToBottom: 'inset(100% 0 0 0)', bottomToTop: 'inset(0 0 100% 0)',
};
/// and before the edge begins to bring it in
const NOT_YET = {
    leftToRight: WIPED.rightToLeft, rightToLeft: WIPED.leftToRight,
    topToBottom: WIPED.bottomToTop, bottomToTop: WIPED.topToBottom,
};
const TOWARDS = { leftToRight: 'right', rightToLeft: 'left', topToBottom: 'bottom', bottomToTop: 'top' };

const isBar = (wipe) => wipe in WIPED;

/// Wipes from the center to the sides: the directions, each gives the way of the points on its side
const FROM_CENTER = {
    'irisWipe rectangle': ['right', 'left', 'top', 'bottom'],
    'irisWipe diamond': ['top left', 'top right', 'bottom right', 'bottom left'],
    'barnDoorWipe vertical': ['right', 'left'],
    'barnDoorWipe horizontal': ['top', 'bottom'],
    'barnDoorWipe diagonalBottomLeft': ['top left', 'bottom right'],
    'barnDoorWipe diagonalTopLeft': ['top right', 'bottom left'],
};
const DIAGONAL = { topLeft: 'bottom right', topRight: 'bottom left' };
const ELLIPSE = { circle: 1, horizontal: 2, vertical: 0.5 }; // width as multiple of the height
const CLOCK = { clockwiseTwelve: 0, clockwiseThree: 90, clockwiseSix: 180, clockwiseNine: 270 };

/// snakeWipe: the squares in the order the snake takes them, [column, row]; snakePath() of the core
function snakePath(subtype, columns, rows) {
    const path = [];
    if (subtype.endsWith('Diagonal')) {
        for (let diagonal = 0; diagonal < columns + rows - 1; ++diagonal)
            for (let i = 0; i <= diagonal; ++i) {
                const row = diagonal % 2 === 0 ? diagonal - i : i;
                if (row < rows && diagonal - row < columns)
                    path.push([diagonal - row, row]);
            }
        return path.map(([column, row]) => [subtype.includes('Right') ? columns - 1 - column : column,
            subtype.startsWith('bottom') ? rows - 1 - row : row]);
    }
    const vertical = subtype === 'topLeftVertical';
    const [lines, length] = vertical ? [columns, rows] : [rows, columns];
    for (let line = 0; line < lines; ++line)
        for (let i = 0; i < length; ++i) {
            const at = line % 2 === 0 ? i : length - 1 - i;
            path.push(vertical ? [line, at] : [at, line]);
        }
    return path;
}

/// Every wipe but barWipe: returns (share) => the style of the mask when that share of the way is done. The core
/// has a picture for them (wipeMap()), but a web page can only be masked with CSS here.
function maskOf(element, wipe, edge, out) {
    const [type, subtype, reverse] = wipe.split(' ');
    if (type !== 'snakeWipe')
        edge = Math.max(edge, 0.01); // never quite hard: smooth slanted edges
    const black = (opacity) => `rgba(0, 0, 0, ${Math.round(opacity * 1000) / 1000})`;
    /// opacity of a point that changes at time (0 to 1)
    const opacity = (time, share) => {
        const left = share * (1 + edge) - time;
        const fresh = left <= 0 ? 0 : left >= edge ? 1 : left / edge;
        return out ? 1 - fresh : fresh;
    };
    /// color stops along the way, 0 to 1 without reverse, for a gradient that begins at from; place: way → CSS
    const stops = (share, from, place) => {
        const time = (way) => (reverse ? 1 - way : way);
        const front = share * (1 + edge);
        const bends = [time(front - edge), time(front)].filter((way) => way > from && way < 1);
        return [from, ...bends.sort((a, b) => a - b), 1]
            .map((way) => `${black(opacity(time(way), share))} ${place(way)}`).join(', ');
    };

    if (type === 'diagonalWipe')
        return (share) => ({ image: `linear-gradient(to ${DIAGONAL[subtype]}, ${stops(share, 0, (way) => `${way * 100}%`)})` });

    if (type === 'ellipseWipe') {
        // reaches the corners at the end
        const height = Math.hypot(element.clientWidth / 2 / ELLIPSE[subtype], element.clientHeight / 2);
        const size = `${height * ELLIPSE[subtype]}px ${height}px`;
        return (share) => ({ image: `radial-gradient(${size} at center, ${stops(share, 0, (way) => `${way * 100}%`)})` });
    }

    if (type === 'clockWipe')
        return (share) => ({ image: `conic-gradient(from ${CLOCK[subtype]}deg, ${stops(share, 0, (way) => `${way * 360}deg`)})` });

    const sides = FROM_CENTER[`${type} ${subtype}`];
    if (sides) {
        // the old one is left outside of the shape: all sides together, the inside: what all sides have in common
        const inside = out === (reverse !== undefined);
        const composite = sides.map((_, i) => (i < sides.length - 1 ? 'source-in' : 'source-over')).join(', ');
        return (share) => {
            // the way begins in the center, the half of the gradient before it belongs to the other side
            const line = stops(share, 0, (way) => `${50 + way * 50}%`);
            return {
                image: sides.map((side) => `linear-gradient(to ${side}, ${black(inside ? 1 : 0)} 50%, ${line})`).join(', '),
                composite: inside ? composite : 'source-over',
            };
        };
    }

    const wide = element.clientWidth >= element.clientHeight;
    const [long, short] = wide ? [element.clientWidth, element.clientHeight] : [element.clientHeight, element.clientWidth];
    const length = Math.min(Math.max(Math.round(8 * long / Math.max(short, 1)), 8), 64);
    const times = Array.from({ length: 8 }, () => []);
    const path = snakePath(subtype, wide ? length : 8, wide ? 8 : length);
    path.forEach(([column, row], i) => {
        times[wide ? row : column][wide ? column : row] = (reverse ? path.length - 1 - i : i) / path.length;
    });
    // a gradient with hard steps for each of the 8 lines
    const positions = times.map((_, line) => (wide ? `0% ${line / 7 * 100}%` : `${line / 7 * 100}% 0%`)).join(', ');
    return (share) => ({
        image: times.map((line) => `linear-gradient(to ${wide ? 'right' : 'bottom'}, ` + line.map((time, i) => {
            const color = black(opacity(time, share));
            return `${color} ${i / length * 100}%, ${color} ${(i + 1) / length * 100}%`;
        }).join(', ') + ')').join(', '),
        size: wide ? '100% 12.5%' : '12.5% 100%',
        position: positions,
    });
}

/// Calls step(progress) in every frame until animation has ended or is cancelled
function follow(animation, step) {
    const { progress } = animation.effect.getComputedTiming();
    if (progress === null) // cancelled
        return;
    step(progress);
    if (progress < 1)
        requestAnimationFrame(() => follow(animation, step));
}

/// Runs a wipe over element, out: it is cut off behind the edge, else before it. edge: width of the soft edge as
/// share of the element, 0 = hard. The returned animation leaves the element as it is at its end; unwipe() after it.
function wipeOver(element, wipe, edge, out, duration) {
    const timing = { duration, easing: 'ease-in-out', fill: 'forwards' };
    if (!isBar(wipe)) {
        const mask = maskOf(element, wipe, edge, out);
        const animation = element.animate([], timing);
        follow(animation, (share) => {
            const { image, size = '100% 100%', position = '0% 0%', composite = 'source-over' } = mask(share);
            element.style.webkitMaskImage = image;
            element.style.webkitMaskSize = size;
            element.style.webkitMaskPosition = position;
            element.style.webkitMaskRepeat = 'no-repeat';
            element.style.webkitMaskComposite = composite;
        });
        return animation;
    }
    if (!(edge > 0))
        return element.animate(out ? [{ clipPath: 'inset(0)' }, { clipPath: WIPED[wipe] }]
            : [{ clipPath: NOT_YET[wipe] }, { clipPath: 'inset(0)' }], timing);

    // a mask that moves over the element: one length behind the edge, the edge, one length before it. -webkit-: the
    // browsers of older screens know only that, the newer ones both
    const total = 2 + edge;
    const [behind, before] = out ? ['transparent', 'black'] : ['black', 'transparent'];
    const across = wipe === 'leftToRight' || wipe === 'rightToLeft';
    const reverse = wipe === 'rightToLeft' || wipe === 'bottomToTop';
    element.style.webkitMaskImage = `linear-gradient(to ${TOWARDS[wipe]}, ` +
        `${behind} ${100 / total}%, ${before} ${100 * (1 + edge) / total}%)`;
    element.style.webkitMaskSize = across ? `${total * 100}% 100%` : `100% ${total * 100}%`;
    element.style.webkitMaskRepeat = 'no-repeat';
    // animate() does not take a -webkit- property: the empty animation gives the time, each frame sets the place
    const animation = element.animate([], timing);
    follow(animation, (progress) => {
        const percent = 100 * (reverse ? progress : 1 - progress);
        element.style.webkitMaskPosition = across ? `${percent}% 0%` : `0% ${percent}%`;
    });
    return animation;
}

function unwipe(element) {
    element.style.webkitMaskImage = '';
    element.style.webkitMaskSize = '';
    element.style.webkitMaskRepeat = '';
    element.style.webkitMaskPosition = '';
    element.style.webkitMaskComposite = '';
}

class Media {
    id;
    kind;     // image, video, audio, web, brush
    label;    // title or src, for the debug dialog
    primary;  // only the first region of an instance reports end and errors
    paused = false;
    element = null;
    shown = false;   // has its first picture
    frozen = false;  // ended, only its last picture is still shown
    leaving = false; // frozen and stopped: goes when the medium after it has its first picture
    covered = false; // frozen, and a newer medium has taken its place: not visible any more
    fading = false;  // fades out, and goes then if it is leaving
    introduced = false; // its transIn has begun (or was not needed)
    transIn;         // milliseconds, 0: none
    transOut;
    transInColor;    // '': crossfade
    transOutColor;
    transInWipe;     // Media::trans_in_wipe of the core, '': crossfade
    transOutWipe;
    transInEdge;     // soft edge of the wipe as share of the region, 0: hard
    transOutEdge;
    tint = null;     // the element with the color over the medium
    tinting = false; // fades into the color of its transOut
    colored = false; // has done so: nothing but the color is visible

    #url = null;
    #fade = null; // the animation of fadeOut()
    #entering = null; // the wipe of fadeIn()
    #done = false; // one end per run, none after the stop
    #reports;

    /// event: the start event of the core; region: its entry for this region (fit, align, volume)
    constructor(event, region, primary, storage, reports) {
        this.id = event.id;
        this.kind = event.kind;
        this.label = event.label;
        this.primary = primary;
        this.transIn = event.transIn ?? 0;
        this.transOut = event.transOut ?? 0;
        this.transInColor = event.transInColor ?? '';
        this.transOutColor = event.transOutColor ?? '';
        this.transInWipe = event.transInWipe ?? '';
        this.transOutWipe = event.transOutWipe ?? '';
        this.transInEdge = region.transInEdge ?? 0;
        this.transOutEdge = region.transOutEdge ?? 0;
        this.#reports = reports;

        if (this.kind === 'web')
            this.#url = storage.webUrl(event.source);
        else if (this.kind !== 'brush')
            this.#url = storage.blobUrl(event.source);
        if (this.#url !== null || this.kind === 'brush')
            this.element = this.#createElement(event, region);
        if (this.kind === 'brush' || this.kind === 'audio')
            this.shown = true;
    }

    /// false if the file is missing; then the core got mediaFailed
    get ready() {
        if (this.element !== null)
            return true;
        this.#failed(MEDIA_ERROR.notAvailable, 'missing in the cache');
        return false;
    }

    get hasPicture() {
        return this.kind !== 'audio';
    }

    get #playable() {
        return this.kind === 'video' || this.kind === 'audio';
    }

    start() {
        if (this.#playable)
            this.#play();
    }

    stop() {
        if (this.#playable && !this.frozen)
            Media.#unload(this.element);
        this.clearTint();
        this.element.remove();
        Storage.release(this.#url);
    }

    /// Keeps the last picture; false if there is none. The frame of a video goes into a canvas and its decoder is
    /// freed at once, before the next video starts. A web page stays as it is: a browser gives no picture of it.
    freeze() {
        if (!this.shown)
            return false;
        if (this.kind === 'video') {
            const video = this.element;
            const canvas = document.createElement('canvas');
            canvas.width = video.videoWidth;
            canvas.height = video.videoHeight;
            const context = canvas.getContext('2d');
            if (context === null || canvas.width === 0 || canvas.height === 0)
                return false;
            context.drawImage(video, 0, 0);
            canvas.className = video.className;
            canvas.hidden = video.hidden;
            canvas.style.objectFit = video.style.objectFit;
            canvas.style.objectPosition = video.style.objectPosition;
            video.replaceWith(canvas);
            this.element = canvas;
            Media.#unload(video);
        }
        this.element.style.pointerEvents = 'none';
        this.frozen = true;
        return true;
    }

    /// The color over the medium, opaque
    showTint(color) {
        this.clearTint();
        this.tint = document.createElement('div');
        this.tint.className = 'media';
        this.tint.style.backgroundColor = color;
        this.tint.style.pointerEvents = 'none';
        this.element.after(this.tint);
    }

    clearTint() {
        this.tint?.remove(); // its animation ends without effect: onfinish checks the element
        this.tint = null;
        this.tinting = false;
        this.colored = false;
    }

    #animateTint(from, to, duration, done) {
        const tint = this.tint;
        tint.animate([{ opacity: from }, { opacity: to }], { duration, fill: 'forwards' }).onfinish = () => {
            if (tint === this.tint)
                done();
        };
    }

    fadeFromColor() {
        this.showTint(this.transInColor);
        this.#animateTint(1, 0, this.transIn, () => this.clearTint());
    }

    fadeToColor(done) {
        if (this.tinting || this.colored)
            return;
        this.showTint(this.transOutColor);
        this.tinting = true;
        this.#animateTint(0, 1, this.transOut, () => {
            this.tinting = false;
            this.colored = true;
            done();
        });
    }

    fadeIn() {
        this.element.style.opacity = '';
        if (this.transInWipe === '') {
            this.element.animate([{ opacity: 0 }, { opacity: 1 }], { duration: this.transIn });
            return;
        }
        this.#entering = wipeOver(this.element, this.transInWipe, this.transInEdge, false, this.transIn);
        this.#entering.onfinish = () => this.#entered();
    }

    #entered() {
        this.#entering?.cancel();
        this.#entering = null;
        unwipe(this.element);
    }

    /// wipe: '' = gets transparent; edge: soft edge of the wipe; done: afterwards; the element is opaque and whole again then
    fadeOut(duration, wipe, edge, done) {
        this.#entered();
        this.fading = true;
        // the color covers the picture completely then, which is hidden (Region)
        const element = this.colored ? this.tint : this.element;
        this.#fade = wipe === '' ? element.animate([{ opacity: 1 }, { opacity: 0 }], { duration, fill: 'forwards' })
            : wipeOver(element, wipe, edge, true, duration);
        this.#fade.onfinish = () => {
            this.cancelFade();
            done();
        };
    }

    cancelFade() {
        this.fading = false;
        this.#fade.onfinish = null;
        unwipe(this.#fade.effect.target);
        this.#fade.cancel();
    }

    /// frees the decoder
    static #unload(element) {
        element.onended = null;
        element.onerror = null;
        element.pause();
        element.removeAttribute('src');
        element.load();
    }

    #firstPicture() {
        if (this.shown)
            return;
        this.shown = true;
        if (this.kind === 'video' && this.primary && this.transOutColor !== '' && Number.isFinite(this.element.duration))
            this.#reports.timeLeft(this.id, (this.element.duration - this.element.currentTime) * 1000);
        this.#reports.shown();
    }

    /// RepeatMedia: again from the beginning; an image just stays
    replay() {
        if (!this.#playable)
            return;
        this.#done = false;
        this.clearTint();
        this.element.currentTime = 0;
        this.#play();
    }

    setPaused(paused) {
        this.paused = paused;
        if (!this.#playable)
            return;
        if (paused)
            this.element.pause();
        else
            this.#play();
    }

    /// Browsers block sound without a user gesture: a video then plays muted (a kiosk browser can allow it, e.g.
    /// Chromium with --autoplay-policy=no-user-gesture-required).
    #play() {
        this.element.play().catch((error) => {
            if (error.name === 'NotAllowedError' && this.kind === 'video' && !this.element.muted) {
                console.warn('sound blocked by the browser, the video plays muted');
                this.element.muted = true;
                this.#play();
            } else if (error.name !== 'AbortError') {
                this.#failed(MEDIA_ERROR.open, `${error.name}: ${error.message}`);
            }
        });
    }

    #finished() {
        if (this.primary && !this.#done) {
            this.#done = true;
            this.#reports.finished(this.id);
        }
    }

    #failed(error, message) {
        console.warn('media failed:', this.label, message);
        if (this.primary && !this.#done) {
            this.#done = true;
            this.#reports.failed(this.id, error, message);
        }
    }

    static #horizontal(align) {
        if (align.endsWith('right')) return 'right';
        if (align === 'center' || align.endsWith('mid')) return 'center';
        return 'left';
    }

    static #vertical(align) {
        if (align.startsWith('bottom')) return 'bottom';
        if (align === 'center' || align.startsWith('mid')) return 'center';
        return 'top';
    }

    #createElement(event, region) {
        let element;
        if (this.kind === 'image') {
            element = document.createElement('img');
            element.style.objectFit = IMAGE_FIT[region.fit] ?? 'none';
            element.style.objectPosition = `${Media.#horizontal(region.align)} ${Media.#vertical(region.align)}`;
            element.onerror = () => this.#failed(MEDIA_ERROR.open, 'cannot load image');
            element.src = this.#url;
            element.decode().catch(() => {}).then(() => { // errors: onerror
                if (element.naturalWidth > 0)
                    this.#firstPicture();
            });
        } else if (this.#playable) {
            element = document.createElement(this.kind);
            element.volume = region.volume;
            // fit and mediaAlign like images (SMIL standard: without fit the original size; the legacy player always
            // kept the aspect inside and centered videos)
            element.style.objectFit = IMAGE_FIT[region.fit] ?? 'none';
            element.style.objectPosition = `${Media.#horizontal(region.align)} ${Media.#vertical(region.align)}`;
            element.onended = () => this.#finished();
            // played already (currentTime runs): it broke off while playing
            element.onerror = () => this.#failed(element.currentTime > 0 ? MEDIA_ERROR.playback : MEDIA_ERROR.open,
                element.error?.message || 'invalid media');
            if (this.kind === 'video') {
                element.requestVideoFrameCallback?.(() => {
                    if (element.readyState >= HTMLMediaElement.HAVE_CURRENT_DATA)
                        this.#firstPicture();
                    else // Chrome may call it before the frame counts as loaded
                        element.addEventListener('loadeddata', () => this.#firstPicture(), { once: true });
                });
                element.addEventListener('timeupdate', () => { // browsers without it, or that do not call it
                    if (element.currentTime > 0)
                        this.#firstPicture();
                });
            }
            element.src = this.#url;
        } else if (this.kind === 'web') {
            element = document.createElement('iframe');
            element.onload = () => {
                try { // like garlic-lib: no scroll bars; only possible for pages of this origin (from the cache)
                    element.contentDocument.body.style.overflow = 'hidden';
                } catch (error) { /* another origin */ }
                this.#firstPicture();
            };
            element.src = this.#url;
        } else { // brush
            element = document.createElement('div');
            element.style.backgroundColor = event.color;
        }
        element.className = 'media';
        if (this.kind !== 'web') // web pages handle their clicks themselves
            element.addEventListener('click', () => {
                if (!element.hidden)
                    this.#reports.activated(this.id);
            });
        return element;
    }
}

/// One <region>: placed relative to the stage, background color and image, its media stacked (the newest on top).
class Region {
    element;
    imageSrc; // the backgroundImage as written in the SMIL
    name;
    media = [];

    constructor(definition) {
        this.imageSrc = definition.imageSrc;
        this.name = definition.name;
        this.element = document.createElement('div');
        this.element.className = 'region';
        const style = this.element.style;
        style.left = `${definition.left * 100}%`;
        style.top = `${definition.top * 100}%`;
        style.width = `${definition.width * 100}%`;
        style.height = `${definition.height * 100}%`;
        style.backgroundColor = definition.color;
        style.backgroundRepeat = REPEAT[definition.repeat] ?? 'repeat';
    }

    add(media) {
        this.media.push(media);
        this.element.append(media.element);
        // from the background: not visible before the fade begins. Not 0: a browser may not draw it at all then and
        // never report the first frame
        if (media.transIn > 0 && media.hasPicture && !this.#cover) {
            if (media.transInColor !== '')
                media.showTint(media.transInColor);
            else
                media.element.style.opacity = '0.01';
        }
        this.#updateOnTop();
    }

    /// true if the instance was shown here
    remove(id) {
        const index = this.media.findIndex((media) => media.id === id);
        if (index < 0)
            return false;
        this.media[index].stop();
        this.media.splice(index, 1);
        this.#updateOnTop();
        return true;
    }

    /// fill: the medium has ended, its last picture stays
    freeze(id) {
        const media = this.find(id);
        if (!media)
            return;
        const hidden = media !== this.#top;
        if (media.freeze())
            media.covered = hidden;
        else
            this.remove(id);
    }

    /// transOut fadeToColor: the medium ends soon and goes on playing under the color until then
    fadeOut(id) {
        const media = this.find(id);
        if (media?.hasPicture && !media.frozen) {
            media.fadeToColor(() => this.settle());
            this.#updateOnTop();
        }
    }

    /// The stop of the core: a still image waits for settle()
    stop(id) {
        const media = this.find(id);
        if (media?.frozen)
            media.leaving = true;
        else if (media)
            this.remove(id);
    }

    /**
     * What happens with the still images, after every change:
     *   on top (nothing came after it)          stays; if stopped it fades out with its transOut, or goes
     *   the medium on top has no picture yet    lies over it
     *   the medium on top has its first picture fades out over it (transIn of that one, else its own transOut) or is
     *                                           covered at once; covered and stopped it goes
     * With a color: transOut "fades out" into the color and goes then; a transIn from a color covers it at once.
     */
    settle() {
        const top = this.#top;
        const cover = this.#cover;
        for (const media of this.media.filter((each) => each.frozen)) {
            if (media === top) {
                media.covered = false;
                if (media.fading && !media.leaving)
                    media.cancelFade();
                if (media.leaving && !media.fading) {
                    if (media.transOut > 0 && media.transOutColor !== '' && !media.colored)
                        media.fadeToColor(() => this.settle());
                    else if (media.transOut > 0 && media.transOutColor === '')
                        media.fadeOut(media.transOut, media.transOutWipe, media.transOutEdge, () => this.#faded(media));
                    else
                        this.remove(media.id);
                }
                continue;
            }
            if (top.shown && !media.covered && !media.fading) {
                const introduce = !top.introduced && top.transIn > 0;
                const intoColor = media.transOutColor !== '';
                let duration = 0;
                if (introduce)
                    duration = top.transInColor === '' ? top.transIn : 0;
                else if (media.leaving && !intoColor)
                    duration = media.transOut;
                if (media === cover && !introduce && media.leaving && intoColor && !media.colored)
                    media.fadeToColor(() => this.settle()); // covered when it is done
                else if (media === cover && duration > 0)
                    media.fadeOut(duration, introduce ? top.transInWipe : media.transOutWipe,
                        introduce ? top.transInEdge : media.transOutEdge, () => this.#faded(media));
                else
                    media.covered = true;
            }
            if (media.covered && media.leaving)
                this.remove(media.id);
        }
        if (top?.shown && !top.introduced) {
            top.introduced = true;
            if (top.transIn > 0 && top.transInColor !== '' && !top.frozen)
                top.fadeFromColor();
            else if (top.transIn > 0 && !cover && !top.frozen)
                top.fadeIn();
            top.element.style.opacity = '';
        }
        if (this.#top !== top) // the one on top went, there may be a still image under it
            this.settle();
        else
            this.#updateOnTop();
    }

    #faded(media) {
        media.covered = true;
        if (media.leaving)
            this.remove(media.id);
        this.settle();
    }

    clear() {
        while (this.media.length > 0)
            this.remove(this.media[0].id);
    }

    find(id) {
        return this.media.find((media) => media.id === id);
    }

    /// a resumed medium comes to the top again
    raise(media) {
        this.media.splice(this.media.indexOf(media), 1);
        this.media.push(media);
        this.element.append(media.element);
        if (media.tint)
            media.element.after(media.tint);
        this.#updateOnTop();
    }

    setPaused(media, paused) {
        media.setPaused(paused);
        this.#updateOnTop(); // a paused web page is hidden
    }

    get #top() {
        return this.media.findLast((media) => media.hasPicture);
    }

    /// The still image that lies over the medium on top, until it has its first picture or while it fades
    get #cover() {
        const top = this.#top;
        return this.media.findLast((media) => media.frozen && !media.covered && media !== top);
    }

    /// Only the topmost medium with a picture is visible, and the still image over it; audio covers nothing.
    #updateOnTop() {
        const top = this.#top;
        const cover = this.#cover;
        for (const media of this.media) {
            media.element.hidden = !media.hasPicture || (media !== top && media !== cover) ||
                (media.kind === 'web' && media.paused);
            media.element.style.zIndex = media === cover ? '2' : '';
            if (media.tint) {
                media.tint.hidden = media.element.hidden;
                media.tint.style.zIndex = media === cover ? '3' : '1';
            }
            // a page that is still loading would show beside a still image that does not fill the region
            const loading = cover && media === top && !top.shown && media.kind === 'web';
            media.element.style.visibility = loading || (media.frozen && media.colored) ? 'hidden' : '';
        }
    }
}

export class Stage {
    #element;
    #storage;
    #reports;
    #regions = [];
    #loading;
    #black;              // adapi:blankScreen: over stage and loading, takes the clicks
    #blanks = new Set(); // instances of running adapi:blankScreen elements
    #downloads = { done: 0, total: 0, bytesDone: 0, bytesTotal: 0 };
    #mediaShown = false; // since the layout: "Loading" only before its first medium, not in gaps later
    #rootImageSrc = '';
    #backgroundUrls = [];

    /// reports: {finished(id), timeLeft(id, ms), failed(id, error, reason), activated(id)}, called when a medium reports to the core
    constructor(element, storage, reports) {
        this.#element = element;
        this.#storage = storage;
        this.#reports = { ...reports, shown: () => this.settle() };
        // "Loading 2 / 7" and a bar while downloads run and no region shows a medium; beside the stage, which a new
        // layout empties
        this.#loading = document.createElement('div');
        this.#loading.id = 'loading';
        this.#loading.hidden = true;
        this.#loading.innerHTML = '<span></span><div class="bar"><div></div></div>';
        element.after(this.#loading);
        this.#black = document.createElement('div');
        this.#black.id = 'black';
        this.#black.hidden = true;
        this.#loading.after(this.#black);
    }

    /// The events of the core that change what is shown.
    handle(event) {
        switch (event.type) {
        case 'layout': this.#newLayout(event); break;
        case 'background': this.#backgroundImage(event); break;
        case 'start': this.#start(event); break;
        case 'fadeOut': this.#regions.forEach((region) => region.fadeOut(event.id)); break;
        case 'freeze': this.#regions.forEach((region) => region.freeze(event.id)); break;
        case 'stop': this.#stop(event.id); break;
        case 'repeat': this.#forEach(event.id, (media) => media.replay()); break;
        case 'pause': this.#forEach(event.id, (media, region) => region.setPaused(media, true)); break;
        case 'resume':
            this.#forEach(event.id, (media, region) => {
                region.setPaused(media, false);
                region.raise(media);
            });
            break;
        case 'downloads':
            this.#downloads = { done: event.done, total: event.total, bytesDone: event.bytesDone, bytesTotal: event.bytesTotal };
            break;
        }
        this.#updateLoading();
    }

    /// After the events of one poll, and when a medium has its first picture
    settle() {
        this.#regions.forEach((region) => region.settle());
    }

    /// Like the sdl player: while downloads run and no medium was shown since the layout; gone with the first medium,
    /// not back in a gap between media later (it would flash), again with the next layout
    #updateLoading() {
        const { done, total, bytesDone, bytesTotal } = this.#downloads;
        if (this.#regions.some((region) => region.media.length > 0))
            this.#mediaShown = true;
        this.#loading.hidden = total === 0 || this.#mediaShown;
        if (this.#loading.hidden)
            return;
        this.#loading.querySelector('span').textContent = `Loading ${Math.min(done + 1, total)} / ${total}`;
        // the bytes of the first download, so the bar moves at once; without a size the files
        const fraction = bytesTotal > 0 ? bytesDone / bytesTotal : done / total;
        this.#loading.querySelector('.bar > div').style.width = `${100 * fraction}%`;
    }

    /// "region: medium" for every medium shown, for the debug dialog
    playing() {
        return this.#regions.flatMap((region) => region.media.filter((media) => !media.frozen)
            .map((media) => `${region.name}: ${media.label}`));
    }

    /// shows a text instead of the media, e.g. when the player ended
    showMessage(text) {
        const message = document.createElement('div');
        message.className = 'message';
        message.textContent = text;
        this.#element.replaceChildren(message);
        this.#regions = [];
    }

    /// A new index: the old media are stopped already (StopMedia come first), so only the regions go, and
    /// still images that waited for a next medium.
    #newLayout(layout) {
        this.#regions.forEach((region) => region.clear());
        this.#mediaShown = false; // a new playlist may wait for its files again
        this.#backgroundUrls.forEach(Storage.release);
        this.#backgroundUrls = [];
        this.#element.replaceChildren();
        this.#element.style.backgroundColor = layout.rootColor;
        this.#element.style.backgroundRepeat = REPEAT[layout.rootRepeat] ?? 'repeat';
        this.#rootImageSrc = layout.rootImageSrc;
        this.#setBackground(this.#element, layout.rootImage);

        this.#regions = layout.regions.map((definition) => {
            const region = new Region(definition);
            this.#setBackground(region.element, definition.image);
            this.#element.append(region.element); // sorted by z-index: the later lies on top
            return region;
        });
    }

    #backgroundImage(image) {
        if (image.src === this.#rootImageSrc)
            this.#setBackground(this.#element, image.path);
        for (const region of this.#regions)
            if (region.imageSrc === image.src)
                this.#setBackground(region.element, image.path);
    }

    #setBackground(element, path) {
        const url = path ? this.#storage.blobUrl(path) : '';
        if (url)
            this.#backgroundUrls.push(url);
        element.style.backgroundImage = url ? `url("${url}")` : '';
    }

    /// shown in all regions with the name of the instance
    #start(event) {
        this.#stop(event.id); // the same instance again: start anew
        if (event.kind === 'command') {
            // adapi:blankScreen: black over the whole screen, like the other players; switching the screen off needs
            // a supervisor, a browser has none
            if (event.source.toLowerCase() === 'adapi:blankscreen') {
                this.#blanks.add(event.id);
                this.#black.hidden = false;
            } else
                this.#reports.failed(event.id, MEDIA_ERROR.open, `unknown command ${event.source}`);
            return;
        }

        let primary = true;
        for (const definition of event.regions) {
            const region = this.#regions[definition.index];
            if (!region)
                continue;
            const media = new Media(event, definition, primary, this.#storage, this.#reports);
            primary = false; // one report per instance, also for a missing file
            if (!media.ready)
                continue;
            region.add(media);
            media.start();
        }
    }

    #stop(id) {
        if (this.#blanks.delete(id))
            this.#black.hidden = this.#blanks.size === 0;
        for (const region of this.#regions)
            region.stop(id);
    }

    #forEach(id, action) {
        for (const region of this.#regions) {
            const media = region.find(id);
            if (media)
                action(media, region);
        }
    }
}
