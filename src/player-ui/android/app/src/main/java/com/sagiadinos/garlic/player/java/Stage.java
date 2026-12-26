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

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Shader;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.LayerDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * What the player shows, like the stage of the JS player and the PlayerWindow of the sdl player: the regions of the
 * current layout by z-index (bottom first), placed relative to the screen, with background color and image; the media
 * of an instance in each of its regions, the newest on top. Only the topmost medium with a picture is visible.
 *
 * fill: a frozen medium stays as still image. It lies over the next medium until that one has its first picture, so
 * there is no black flash between them; only then it goes, even if its stop came before. transIn, transOut: it does not
 * go at once then, but fades out over the next medium or to the background. With a color (fadeToColor, fadeFromColor) an
 * area of that color over the medium, its tint, fades in or out instead.
 */
final class Stage extends FrameLayout
{
    /** One region: its media stacked, background color and image tiled like CSS repeat, repeatX, repeatY, noRepeat */
    static final class Region extends FrameLayout
    {
        final String      name;
        final double      left, top, width, height;
        final int         z;
        final Integer     color;
        final String      image_src;
        final String      repeat;
        final List<Media> media = new ArrayList<>();

        Region(Context context, JSONObject definition)
        {
            super(context);
            name      = definition.optString("name");
            left      = definition.optDouble("left", 0);
            top       = definition.optDouble("top", 0);
            width     = definition.optDouble("width", 1);
            height    = definition.optDouble("height", 1);
            z         = definition.optInt("z", 0);
            color     = definition.isNull("color") ? null : (int) definition.optLong("color");
            image_src = definition.optString("imageSrc");
            repeat    = definition.optString("repeat");
            setClipChildren(true);
            setBackground(background(color, definition.optString("image"), repeat));
        }

        @Override
        protected boolean drawChild(Canvas canvas, View child, long time)
        {
            for (Media medium : media)
            {
                Wipe wipe = medium.wipeOf(child);
                if (wipe != null)
                    return wipe.draw(canvas, () -> super.drawChild(canvas, child, time));
            }
            return super.drawChild(canvas, child, time);
        }

        void add(Media medium)
        {
            media.add(medium);
            View view = medium.view();
            // from the background: not visible before the fade begins; not 0, a web page may not be drawn at all then
            if (medium.canFadeIn() && cover() == null)
                view.setAlpha(0.01f);
            if (medium.fadesFromColor() && cover() == null)
                medium.showTint(medium.trans_in_color);
            if (view != null)
                addView(view, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
            update();
        }

        Media find(long id)
        {
            for (Media medium : media)
                if (medium.id == id)
                    return medium;
            return null;
        }

        void remove(long id)
        {
            Media medium = find(id);
            if (medium == null)
                return;
            medium.stop();
            medium.clearTint();
            media.remove(medium);
            if (medium.view() != null)
                removeView(medium.view());
            update();
        }

        /** fill: the medium has ended, its last picture stays; done when its decoder is free */
        void freeze(long id, Runnable done)
        {
            Media medium = find(id);
            if (medium == null || !medium.hasPicture() || !medium.picture)
            {
                remove(id);
                done.run();
                return;
            }
            medium.frozen  = true;
            medium.covered = medium != top();
            medium.freeze(done);
        }

        /** transOut fadeToColor: the medium ends soon and goes on playing under the color until then */
        void fadeOut(long id)
        {
            Media medium = find(id);
            if (medium == null || medium.frozen || !medium.fadesToColor())
                return;
            medium.fadeToColor(this::settle);
            update();
        }

        /** The stop of the core: a still image waits for settle() */
        void stop(long id)
        {
            Media medium = find(id);
            if (medium != null && medium.frozen)
                medium.leaving = true;
            else
                remove(id);
        }

        /**
         * What happens with the still images, after every change:
         *   on top (nothing came after it)          stays; if stopped it fades out with its transOut, or goes
         *   the medium on top has no picture yet    lies over it
         *   the medium on top has its first picture fades out over it (transIn of that one, else its own transOut) or
         *                                           is covered at once; covered and stopped it goes
         * With a color: transOut "fades out" into the color and goes then; a transIn from a color covers it at once.
         */
        void settle()
        {
            Media top   = top();
            Media cover = cover();
            for (Media medium : new ArrayList<>(media))
            {
                if (!medium.frozen)
                    continue;
                if (!medium.picture) // it could not be copied
                {
                    remove(medium.id);
                    continue;
                }
                if (medium == top)
                {
                    medium.covered = false;
                    if (medium.fading && !medium.leaving)
                        medium.cancelFade();
                    if (medium.leaving && !medium.fading)
                    {
                        if (medium.fadesToColor() && !medium.colored)
                            medium.fadeToColor(this::settle);
                        else if (medium.trans_out > 0 && !medium.fadesToColor())
                            medium.fadeOut(medium.trans_out, medium.trans_out_wipe, medium.trans_out_edge, () -> faded(medium));
                        else
                            remove(medium.id);
                    }
                    continue;
                }
                if (top.picture && !medium.covered && !medium.fading)
                {
                    boolean introduce = !top.introduced && top.trans_in > 0;
                    long    duration  = 0;
                    if (introduce && !top.fadesFromColor())
                        duration = top.trans_in;
                    if (!introduce && medium.leaving && !medium.fadesToColor())
                        duration = medium.trans_out;
                    if (medium == cover && !introduce && medium.leaving && medium.fadesToColor() && !medium.colored)
                        medium.fadeToColor(this::settle); // covered when it is done
                    else if (medium == cover && duration > 0)
                        medium.fadeOut(duration, introduce ? top.trans_in_wipe : medium.trans_out_wipe,
                                       introduce ? top.trans_in_edge : medium.trans_out_edge, () -> faded(medium));
                    else
                        medium.covered = true;
                }
                if (medium.covered && medium.leaving)
                    remove(medium.id);
            }
            if (top != null && top.picture && !top.introduced)
            {
                top.introduced = true;
                if (top.fadesFromColor() && !top.frozen)
                    top.fadeFromColor();
                if (top.canFadeIn() && cover == null && !top.frozen)
                    top.fadeIn();
                else if (!top.fading)
                    top.view().setAlpha(1);
            }
            if (top() != top) // the one on top went, there may be a still image under it
                settle();
            else
                update();
        }

        private void faded(Media medium)
        {
            medium.covered = true;
            if (medium.leaving)
                remove(medium.id);
            settle();
        }

        void raise(Media medium)
        {
            media.remove(medium);
            media.add(medium);
            if (medium.view() != null)
                medium.view().bringToFront();
            update();
        }

        void clear()
        {
            for (Media medium : new ArrayList<>(media))
            {
                medium.stop();
                medium.clearTint();
            }
            media.clear();
            removeAllViews();
        }

        private Media top()
        {
            Media top = null;
            for (Media medium : media)
                if (medium.hasPicture())
                    top = medium;
            return top;
        }

        /** The still image that lies over the medium on top, until it has its first picture or while it fades */
        private Media cover()
        {
            Media top   = top();
            Media cover = null;
            for (Media medium : media)
                if (medium.frozen && medium.picture && !medium.covered && medium != top)
                    cover = medium;
            return cover;
        }

        /**
         * The topmost medium with a picture is visible, a paused web page not (like the JS player), and the still image
         * over it: over, because the SurfaceView of a video punches its hole into everything under it before the first
         * frame comes.
         */
        void update()
        {
            Media top   = top();
            Media cover = cover();
            for (Media medium : media)
            {
                if (medium.view() == null)
                    continue;
                boolean shown = (medium == top || medium == cover) && !(medium.kind.equals("web") && medium.paused);
                medium.view().setVisibility(shown && !(medium.frozen && medium.colored) ? VISIBLE : INVISIBLE);
                if (medium.tint == null)
                    continue;
                if (medium.tint.getParent() == null)
                    addView(medium.tint, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
                medium.tint.setVisibility(shown ? VISIBLE : INVISIBLE);
            }
            // from below: the medium on top, its color, the still image, its color
            List<View> order = new ArrayList<>();
            if (top != null && top.tint != null)
                order.add(top.tint);
            if (cover != null)
                order.add(cover.view());
            if (cover != null && cover.tint != null)
                order.add(cover.tint);
            boolean sorted = true;
            for (int i = 0; i < order.size(); ++i)
                sorted = sorted && getChildAt(getChildCount() - order.size() + i) == order.get(i);
            if (!sorted)
                for (View view : order)
                    view.bringToFront();
        }

        Media topMedium()
        {
            return media.isEmpty() ? null : media.get(media.size() - 1);
        }
    }

    private final List<Region> regions = new ArrayList<>();
    private JSONObject         layout;

    Stage(Context context)
    {
        super(context);
        setBackgroundColor(Color.BLACK);
    }

    List<Region> regions() { return regions; }

    boolean showsMedia()
    {
        for (Region region : regions)
            if (!region.media.isEmpty())
                return true;
        return false;
    }

    /** "region: medium" for every medium shown, for the debug dialog */
    List<String> playing()
    {
        List<String> lines = new ArrayList<>();
        for (Region region : regions)
            for (Media medium : region.media)
                if (!medium.frozen)
                    lines.add(region.name + ": " + medium.label);
        return lines;
    }

    /** A new index: the old media are stopped already (StopMedia come first), so only the regions go. */
    void newLayout(JSONObject next)
    {
        clearAll();
        layout = next;
        Integer root_color = next.isNull("rootColor") ? null : (int) next.optLong("rootColor");
        setBackground(background(root_color != null ? root_color : Color.BLACK, next.optString("rootImage"), next.optString("rootRepeat")));
        JSONArray definitions = next.optJSONArray("regions");
        List<Region> sorted = new ArrayList<>();
        for (int i = 0; definitions != null && i < definitions.length(); ++i)
            sorted.add(new Region(getContext(), definitions.optJSONObject(i)));
        regions.addAll(sorted); // indices of the core stay valid
        sorted.sort((a, b) -> Integer.compare(a.z, b.z)); // stable: document order within a z-index
        for (Region region : sorted)
            addView(region);
        requestLayout();
    }

    /** A background image that came after the layout */
    void backgroundImage(String src, String path)
    {
        if (layout == null)
            return;
        if (src.equals(layout.optString("rootImageSrc")))
        {
            Integer root_color = layout.isNull("rootColor") ? null : (int) layout.optLong("rootColor");
            setBackground(background(root_color != null ? root_color : Color.BLACK, path, layout.optString("rootRepeat")));
        }
        for (Region region : regions)
            if (src.equals(region.image_src))
                region.setBackground(background(region.color, path, region.repeat));
    }

    Region region(int index)
    {
        return index >= 0 && index < regions.size() ? regions.get(index) : null;
    }

    void stop(long id)
    {
        for (Region region : regions)
            region.stop(id);
    }

    /** After the events of the core, and when a medium has its first picture */
    void settle()
    {
        for (Region region : regions)
            region.settle();
    }

    void clearAll()
    {
        for (Region region : regions)
            region.clear();
        regions.clear();
        removeAllViews();
    }

    /** The regions by their part (0..1) of the screen: the layout is scaled to any screen like the other players */
    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b)
    {
        int w = r - l;
        int h = b - t;
        for (int i = 0; i < getChildCount(); ++i)
        {
            View child = getChildAt(i);
            if (child instanceof Region)
            {
                Region region = (Region) child;
                int x = (int) Math.round(region.left * w);
                int y = (int) Math.round(region.top * h);
                int rw = (int) Math.round(region.width * w);
                int rh = (int) Math.round(region.height * h);
                region.measure(MeasureSpec.makeMeasureSpec(rw, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(rh, MeasureSpec.EXACTLY));
                region.layout(x, y, x + rw, y + rh);
            }
            else
            {
                child.measure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(h, MeasureSpec.EXACTLY));
                child.layout(0, 0, w, h);
            }
        }
    }

    /** Color, then the image at its own size from the top left corner, repeated like the CSS of the Qt players */
    static Drawable background(Integer color, String path, String repeat)
    {
        Drawable fill = new ColorDrawable(color != null ? color : Color.TRANSPARENT);
        if (path == null || path.isEmpty())
            return fill;
        Bitmap bitmap = BitmapFactory.decodeFile(path);
        if (bitmap == null)
            return fill;
        BitmapDrawable image = new BitmapDrawable(null, bitmap);
        image.setGravity(Gravity.TOP | Gravity.START);
        switch (repeat)
        {
            case "repeatx": image.setTileModeX(Shader.TileMode.REPEAT); break;
            case "repeaty": image.setTileModeY(Shader.TileMode.REPEAT); break;
            case "norepeat": break;
            default: image.setTileModeXY(Shader.TileMode.REPEAT, Shader.TileMode.REPEAT); break;
        }
        return new LayerDrawable(new Drawable[]{fill, image});
    }
}
