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
package com.sagiadinos.garlic.player.java;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Rect;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.view.PixelCopy;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.LinearInterpolator;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;
import android.widget.ImageView;

import androidx.annotation.NonNull;

import java.io.File;
import java.io.IOException;

/**
 * One medium in one region, like the Media of the sdl and the JS player. Only the first region of an instance reports
 * its end and errors to the core (primary). The view lies in the region; only the topmost medium with a picture is
 * visible (Region), audio covers nothing.
 */
abstract class Media
{
    interface Reports
    {
        void finished(long id);
        void failed(long id, int error, String reason);
        void timeLeft(long id, long left_ms); // a video that fades to a color ends in this time
        void pictureShown(); // a medium has its first picture: the still image over it may go
    }

    /// Why a medium failed, smil::MediaError of the core: the events MEDIA_NOT_AVAILABLE, _OPEN_ERROR, _PLAYBACK_ERROR
    static final int NOT_AVAILABLE = 0;
    static final int OPEN          = 1;
    static final int PLAYBACK      = 2;

    final long    id;
    final String  kind;
    final String  label;
    final boolean primary;
    final Reports reports;
    boolean       paused;
    boolean       picture; // has its first picture
    boolean       frozen;  // fill: ended, only its last picture is still shown
    boolean       leaving; // frozen and stopped: goes when the medium after it has its first picture
    boolean       covered; // frozen, and a newer medium has taken its place: not visible any more
    boolean       fading;  // fades out, and goes then if it is leaving
    boolean       introduced; // its transIn has begun (or was not needed)
    long          trans_in;   // milliseconds, 0: none
    long          trans_out;
    Integer       trans_in_color;  // null: crossfade
    Integer       trans_out_color;
    String        trans_in_wipe  = ""; // barWipe: leftToRight, rightToLeft, topToBottom, bottomToTop; "": crossfade
    String        trans_out_wipe = "";
    View          tint;    // fadeToColor, fadeFromColor: the color over the medium; the region adds it
    boolean       tinting; // fades into the color of its transOut
    boolean       colored; // has done so: nothing but the color is visible
    private View     fading_view;
    private Animator wiping;
    private boolean done;

    Media(long id, String kind, String label, boolean primary, Reports reports)
    {
        this.id      = id;
        this.kind    = kind;
        this.label   = label;
        this.primary = primary;
        this.reports = reports;
    }

    /** null for audio */
    abstract View view();
    abstract void start();
    abstract void stop();
    void pause() { paused = true; }
    void resume() { paused = false; }
    void replay() {}
    boolean hasPicture() { return view() != null; }

    /**
     * FreezeMedia (fill): the last picture stays, everything else is freed (decoder, web page). done runs when that has
     * happened, maybe at once; the caller starts nothing before, so there are never two decoders. If there is no
     * picture after all, picture is false then.
     */
    void freeze(Runnable done) { done.run(); }

    /**
     * A video cannot fade in: its SurfaceView lies behind the window and has no opacity. It cuts, unless a still image
     * lies over it and fades out.
     */
    boolean canFadeIn() { return trans_in > 0 && trans_in_color == null && hasPicture() && !kind.equals("video"); }

    boolean fadesFromColor() { return trans_in > 0 && trans_in_color != null && hasPicture(); }
    boolean fadesToColor() { return trans_out > 0 && trans_out_color != null && hasPicture(); }

    /** The color over the medium, opaque; it works over a video too */
    void showTint(int color)
    {
        clearTint();
        tint = new View(view().getContext());
        tint.setBackgroundColor(color);
    }

    void clearTint()
    {
        if (tint != null)
        {
            tint.animate().withEndAction(null).cancel();
            if (tint.getParent() instanceof ViewGroup)
                ((ViewGroup) tint.getParent()).removeView(tint);
        }
        tint    = null;
        tinting = false;
        colored = false;
    }

    void fadeFromColor()
    {
        showTint(trans_in_color);
        tint.animate().alpha(0).setDuration(trans_in).withEndAction(this::clearTint);
    }

    void fadeToColor(Runnable done)
    {
        if (tinting || colored)
            return;
        showTint(trans_out_color);
        tint.setAlpha(0);
        tinting = true;
        tint.animate().alpha(1).setDuration(trans_out).withEndAction(() -> {
            tinting = false;
            colored = true;
            done.run();
        });
    }

    void fadeIn()
    {
        if (trans_in_wipe.isEmpty())
        {
            view().animate().alpha(1).setDuration(trans_in);
            return;
        }
        view().setAlpha(1);
        wipe(view(), trans_in_wipe, false, trans_in, () -> {});
    }

    /**
     * barWipe: an edge goes over the view, which is cut off behind it (out) or before it. Nothing under the view is
     * touched, so a video plays there as usual.
     */
    private void wipe(View view, String wipe, boolean out, long duration, Runnable done)
    {
        cancelWipe(view);
        ValueAnimator animator = ValueAnimator.ofFloat(0, 1);
        animator.setInterpolator(new LinearInterpolator());
        animator.setDuration(duration);
        animator.addUpdateListener(animation ->
            view.setClipBounds(wipePart(view.getWidth(), view.getHeight(), wipe, animation.getAnimatedFraction(), out)));
        animator.addListener(new AnimatorListenerAdapter()
        {
            @Override
            public void onAnimationEnd(Animator animation)
            {
                cancelWipe(view);
                done.run();
            }
        });
        wiping = animator;
        view.setClipBounds(wipePart(view.getWidth(), view.getHeight(), wipe, 0, out));
        animator.start();
    }

    private void cancelWipe(View view)
    {
        if (wiping != null)
        {
            wiping.removeAllListeners(); // cancel() would report the end
            wiping.cancel();
        }
        wiping = null;
        view.setClipBounds(null);
    }

    /** The part the edge has gone over when share of its way is done, or the rest (wipePart of the sdl player) */
    static Rect wipePart(int width, int height, String wipe, float share, boolean rest)
    {
        boolean across  = wipe.equals("leftToRight") || wipe.equals("rightToLeft");
        boolean reverse = wipe.equals("rightToLeft") || wipe.equals("bottomToTop");
        int     length  = across ? width : height;
        int     done    = (int) (length * share);
        int     size    = rest ? length - done : done;
        int     start   = rest == reverse ? 0 : length - size;
        return across ? new Rect(start, 0, start + size, height) : new Rect(0, start, width, start + size);
    }

    /** wipe: "" = gets transparent; done: afterwards; the view is opaque and whole again then */
    void fadeOut(long duration, String wipe, Runnable done)
    {
        fading      = true;
        fading_view = colored ? tint : view(); // the color covers the picture completely then, which is hidden
        if (!wipe.isEmpty())
        {
            wipe(fading_view, wipe, true, duration, () -> {
                cancelFade();
                done.run();
            });
            return;
        }
        fading_view.animate().alpha(0).setDuration(duration).withEndAction(() -> {
            cancelFade();
            done.run();
        });
    }

    void cancelFade()
    {
        fading = false;
        fading_view.animate().withEndAction(null).cancel();
        fading_view.setAlpha(1);
        cancelWipe(fading_view);
    }

    void firstPicture()
    {
        if (picture || frozen)
            return;
        picture = true;
        reports.pictureShown();
    }

    /** An ImageView that fills its place */
    static ImageView still(Context context, Bitmap bitmap)
    {
        ImageView image = new ImageView(context);
        image.setScaleType(ImageView.ScaleType.FIT_XY);
        image.setImageBitmap(bitmap);
        return image;
    }

    /** null if the memory does not suffice: then there is no still image, the player goes on */
    static Bitmap bitmap(int width, int height)
    {
        try
        {
            return Bitmap.createBitmap(Math.max(1, width), Math.max(1, height), Bitmap.Config.ARGB_8888);
        }
        catch (OutOfMemoryError error)
        {
            android.util.Log.w("garlic-player", "no memory for a still image " + width + "x" + height);
            return null;
        }
    }

    void finished()
    {
        if (primary && !done)
        {
            done = true;
            reports.finished(id);
        }
    }

    void failed(int error, String why)
    {
        android.util.Log.w("garlic-player", "media failed: " + label + ": " + why);
        if (primary && !done)
        {
            done = true;
            reports.failed(id, error, why);
        }
    }

    /** A local path as file:// URL (query and fragment kept, like fileUrl of the sdl player), a URL as it is */
    static Uri uri(String source)
    {
        if (source.contains("://") || source.startsWith("data:"))
            return Uri.parse(source);
        return Uri.parse("file://" + Uri.encode(source, "/?#&=;,:+-._~%"));
    }

    // ------------------------------------------------------------------ image

    /** Decoded at most at the size of the screen: a 4K image on a device with 1 GB would take 32 MB per copy */
    static final class Image extends Media
    {
        private final FitFrame  frame;
        private final ImageView image;
        private final String    source;

        Image(Context context, long id, String label, boolean primary, Reports reports, String source, String fit,
              String align)
        {
            super(id, "image", label, primary, reports);
            this.source = source;
            frame       = new FitFrame(context, fit, align);
            image       = new ImageView(context);
            image.setScaleType(ImageView.ScaleType.FIT_XY);
            frame.addView(image);
        }

        @Override View view() { return frame; }

        @Override
        void start()
        {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds    = true;
            String path = source.startsWith("file://") ? Uri.parse(source).getPath() : source;
            BitmapFactory.decodeFile(path, bounds);
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0)
            {
                failed(OPEN, "cannot load image");
                return;
            }
            DisplayMetrics screen = frame.getResources().getDisplayMetrics();
            int sample = 1;
            while (bounds.outWidth / (sample * 2) >= screen.widthPixels && bounds.outHeight / (sample * 2) >= screen.heightPixels)
                sample *= 2;
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inSampleSize          = sample;
            Bitmap bitmap = BitmapFactory.decodeFile(path, options);
            if (bitmap == null)
            {
                failed(OPEN, "cannot decode image");
                return;
            }
            image.setImageBitmap(bitmap);
            frame.setContentSize(bounds.outWidth, bounds.outHeight); // fit by the original size
            firstPicture();
        }

        @Override
        void stop()
        {
            image.setImageDrawable(null);
        }
    }

    // ------------------------------------------------------------------ video and audio

    /**
     * android.media.MediaPlayer of the system (the decoders of the device), like the Qt player before. Video into a
     * SurfaceView: SurfaceFlinger shows each frame at its time (a TextureView takes it at the next draw of the app and
     * judders). The SurfaceView lies behind the window and punches a hole into it, so regions of a higher z-index lie
     * over the video, those of a lower one under it. The surface comes and goes with the view (SurfaceHolder).
     */
    static final class AudioVideo extends Media implements SurfaceHolder.Callback
    {
        private final Context     context;
        private final FitFrame    frame; // null for audio
        private final SurfaceView surface;
        private final String      source;
        private final float       volume;
        private MediaPlayer       player;
        private boolean           prepared;
        private Runnable          freezing; // from freeze() until the decoder is free
        private final Handler     ui = new Handler(Looper.getMainLooper());

        private static final long FIRST_FRAME_MS  = 500;  // devices that do not report the first frame
        private static final long STILL_DRAWN_MS  = 50;   // the still image is on the screen, three frames
        private static final long COPY_TIMEOUT_MS = 1000;

        AudioVideo(Context context, long id, String kind, String label, boolean primary, Reports reports, String source,
                   String fit, String align, double volume)
        {
            super(id, kind, label, primary, reports);
            this.context = context;
            this.source  = source;
            this.volume  = (float) volume;
            if (kind.equals("video"))
            {
                frame   = new FitFrame(context, fit, align);
                surface = new SurfaceView(context);
                surface.getHolder().addCallback(this);
                frame.addView(surface);
            }
            else
            {
                frame   = null;
                surface = null;
            }
        }

        @Override View view() { return frame; }

        @Override
        void start()
        {
            player   = new MediaPlayer();
            prepared = false;
            player.setOnPreparedListener(mp -> {
                prepared = true;
                if (!paused)
                    mp.start();
                ui.postDelayed(() -> {
                    if (player == mp)
                        firstPicture();
                }, FIRST_FRAME_MS);
            });
            player.setOnInfoListener((mp, what, extra) -> {
                if (what == MediaPlayer.MEDIA_INFO_VIDEO_RENDERING_START)
                    firstPicture();
                return false;
            });
            player.setOnCompletionListener(mp -> finished());
            player.setOnErrorListener((mp, what, extra) -> {
                failed(prepared ? PLAYBACK : OPEN, "MediaPlayer error " + what + " " + extra);
                return true; // no completion afterwards
            });
            player.setOnVideoSizeChangedListener((mp, width, height) -> {
                if (frame != null && width > 0 && height > 0)
                    frame.setContentSize(width, height);
            });
            if (surface != null && surface.getHolder().getSurface().isValid())
                player.setDisplay(surface.getHolder());
            player.setVolume(volume, volume);
            try
            {
                player.setDataSource(context, uri(source));
            }
            catch (IOException | RuntimeException error)
            {
                failed(OPEN, "cannot open: " + error.getMessage());
                return;
            }
            player.prepareAsync();
        }

        @Override
        void firstPicture()
        {
            boolean first = !picture && !frozen;
            super.firstPicture();
            if (!first || !primary || !fadesToColor() || player == null)
                return;
            int length = player.getDuration();
            if (length > 0)
                reports.timeLeft(id, length - player.getCurrentPosition());
        }

        @Override
        void stop()
        {
            if (player != null)
                player.release();
            player   = null;
            prepared = false;
            finishFreeze();
        }

        /**
         * The last frame lies in the surface until the player is released: PixelCopy takes it (asynchronous) for an
         * ImageView over the surface. Only when that is on the screen the player and the surface go, so there is no
         * black in between.
         */
        @Override
        void freeze(Runnable done)
        {
            freezing = done;
            DisplayMetrics screen = context.getResources().getDisplayMetrics();
            float  scale  = Math.min(1f, Math.min(screen.widthPixels / (float) Math.max(1, surface.getWidth()),
                                                  screen.heightPixels / (float) Math.max(1, surface.getHeight())));
            Bitmap bitmap = surface.getHolder().getSurface().isValid()
                                ? bitmap(Math.round(surface.getWidth() * scale), Math.round(surface.getHeight() * scale))
                                : null;
            if (bitmap == null)
            {
                withoutStill();
                return;
            }
            Runnable timeout = this::withoutStill;
            ui.postDelayed(timeout, COPY_TIMEOUT_MS);
            try
            {
                PixelCopy.request(surface, bitmap, result -> {
                    ui.removeCallbacks(timeout);
                    if (freezing == null) // stopped meanwhile, or too late
                        return;
                    if (result != PixelCopy.SUCCESS)
                    {
                        withoutStill();
                        return;
                    }
                    frame.addView(still(context, bitmap));
                    ui.postDelayed(() -> {
                        if (freezing == null)
                            return;
                        frame.removeView(surface);
                        stop();
                    }, STILL_DRAWN_MS);
                }, ui);
            }
            catch (IllegalArgumentException error) // the surface is gone
            {
                ui.removeCallbacks(timeout);
                withoutStill();
            }
        }

        private void withoutStill()
        {
            if (freezing == null)
                return;
            android.util.Log.w("garlic-player", "no still image of " + label);
            picture = false;
            stop();
        }

        private void finishFreeze()
        {
            Runnable done = freezing;
            freezing      = null;
            if (done != null)
                done.run();
        }

        @Override
        void pause()
        {
            super.pause();
            if (player != null && prepared && player.isPlaying())
                player.pause();
        }

        @Override
        void resume()
        {
            super.resume();
            if (player != null && prepared)
                player.start();
        }

        @Override
        void replay()
        {
            if (player == null || !prepared)
                return;
            player.seekTo(0);
            if (!paused)
                player.start();
        }

        @Override
        public void surfaceCreated(@NonNull SurfaceHolder holder)
        {
            if (player != null)
                player.setDisplay(holder);
        }

        @Override
        public void surfaceDestroyed(@NonNull SurfaceHolder holder)
        {
            if (player != null)
                player.setDisplay(null);
        }

        @Override public void surfaceChanged(@NonNull SurfaceHolder holder, int format, int width, int height) {}
    }

    // ------------------------------------------------------------------ web page

    /**
     * The WebView of the system. Like the other players: local files may read remote data and other files, media play
     * without a gesture, no new windows, no scroll bars after loading. The duration comes from the core (dur).
     */
    static final class Web extends Media
    {
        private final FrameLayout holder; // the page, later its still image
        private final WebView     web;
        private final String      source;
        private boolean           closed;

        @SuppressLint("SetJavaScriptEnabled")
        Web(Context context, long id, String label, boolean primary, Reports reports, String source)
        {
            super(id, "web", label, primary, reports);
            this.source = source;
            holder      = new FrameLayout(context);
            web         = new WebView(context);
            holder.addView(web);
            web.setBackgroundColor(Color.WHITE); // opaque white like Chromium in a window (garlic-lib, Qt players)
            WebSettings settings = web.getSettings();
            settings.setJavaScriptEnabled(true);
            settings.setDomStorageEnabled(true);
            settings.setAllowFileAccess(true);
            settings.setAllowFileAccessFromFileURLs(true);
            settings.setAllowUniversalAccessFromFileURLs(true);
            settings.setMixedContentMode(WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
            settings.setMediaPlaybackRequiresUserGesture(false);
            settings.setSupportMultipleWindows(false);
            web.setVerticalScrollBarEnabled(false);
            web.setHorizontalScrollBarEnabled(false);
            web.setWebViewClient(new WebViewClient()
            {
                @Override
                public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request)
                {
                    return false; // links open in the region, never in another app
                }

                @Override
                public void onPageCommitVisible(WebView view, String url)
                {
                    firstPicture(); // the next draw shows the page
                }

                @Override
                public void onPageFinished(WebView view, String url)
                {
                    firstPicture();
                    view.evaluateJavascript("document.body && (document.body.style.overflow = 'hidden');", null);
                }
            });
        }

        @Override View view() { return holder; }

        @Override
        void start()
        {
            web.loadUrl(uri(source).toString());
        }

        @Override
        void stop()
        {
            if (closed)
                return;
            closed = true;
            holder.removeView(web); // destroy() wants it out of the window
            web.stopLoading();
            web.loadUrl("about:blank");
            web.destroy();
        }

        @Override
        void freeze(Runnable done)
        {
            Bitmap bitmap = bitmap(web.getWidth(), web.getHeight());
            if (bitmap != null)
            {
                Canvas canvas = new Canvas(bitmap);
                canvas.translate(-web.getScrollX(), -web.getScrollY());
                web.draw(canvas);
                holder.addView(still(holder.getContext(), bitmap));
            }
            else
                picture = false;
            stop();
            done.run();
        }

        @Override
        void pause()
        {
            super.pause();
            web.onPause();
        }

        @Override
        void resume()
        {
            super.resume();
            web.onResume();
        }

        @Override
        void replay()
        {
            web.reload();
        }
    }

    // ------------------------------------------------------------------ brush

    static final class Brush extends Media
    {
        private final View view;

        Brush(Context context, long id, String label, boolean primary, Reports reports, Integer color)
        {
            super(id, "brush", label, primary, reports);
            view = new View(context);
            view.setBackgroundColor(color != null ? color : Color.TRANSPARENT);
            picture = true;
        }

        @Override View view() { return view; }
        @Override void start() {}
        @Override void stop() {}
    }

    /** A file that is no medium: MediaPlayer and BitmapFactory read local paths, so the cache file must be there */
    static boolean missing(String source)
    {
        return !source.contains("://") && !source.startsWith("data:") && !new File(source.split("[?#]")[0]).exists();
    }
}
