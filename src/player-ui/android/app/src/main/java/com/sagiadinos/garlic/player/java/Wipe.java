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
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;

import com.sagiadinos.garlic.player.NativeCore;

import java.util.function.BooleanSupplier;

/**
 * A wipe goes over a view, which is cut off behind its edge (out) or before it. barWipe has one straight edge; the other
 * ones come as a map of the core that says for each point when it changes, and become a mask over the view. The region draws the view with
 * draw(); nothing under it is touched, so a video plays there as usual.
 */
final class Wipe
{
    final View view;

    private final boolean       across;
    private final boolean       reverse;
    private final boolean       out;
    private final float         edge; // width of the soft edge as share of the view, 0: hard
    private final ValueAnimator animator = ValueAnimator.ofFloat(0, 1); // starts and stops gently
    private final Paint         mask     = new Paint();
    private float               share;
    private final String        wipe;
    private final boolean       bar;
    private char[]              map; // width, height, times
    private Bitmap              map_mask;
    private int[]               pixels;

    Wipe(View view, String wipe, float edge, boolean out, long duration, Runnable done)
    {
        this.view = view;
        this.edge = Math.max(0, edge);
        this.out  = out;
        this.wipe = wipe;
        bar       = wipe.equals("leftToRight") || wipe.equals("rightToLeft") || wipe.equals("topToBottom") ||
                    wipe.equals("bottomToTop");
        mask.setFilterBitmap(true);
        across    = wipe.equals("leftToRight") || wipe.equals("rightToLeft");
        reverse   = wipe.equals("rightToLeft") || wipe.equals("bottomToTop");
        mask.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.DST_IN));
        animator.setDuration(duration);
        animator.addUpdateListener(animation -> {
            share = (float) animation.getAnimatedValue();
            redraw();
        });
        animator.addListener(new AnimatorListenerAdapter()
        {
            @Override public void onAnimationEnd(Animator animation) { done.run(); }
        });
        animator.start();
    }

    /** done does not run */
    void cancel()
    {
        animator.removeAllListeners();
        animator.cancel();
        redraw();
    }

    private void redraw()
    {
        if (view.getParent() instanceof View)
            ((View) view.getParent()).invalidate();
    }

    /** In drawChild() of the region, whose size the view has */
    boolean draw(Canvas canvas, BooleanSupplier draw_view)
    {
        if (!bar)
            return drawMasked(canvas, draw_view);
        float length = across ? view.getWidth() : view.getHeight();
        float soft   = edge * length;
        float front  = share * (length + soft);
        // the part of the way in which the view is visible, the soft edge included
        float from   = out ? Math.max(0, front - soft) : 0;
        float to     = out ? length : Math.min(length, front);
        if (to <= from)
            return false;

        RectF visible = across ? new RectF(at(from, length), 0, at(to, length), view.getHeight())
                               : new RectF(0, at(from, length), view.getWidth(), at(to, length));
        visible.sort();
        int     saved = soft > 0 ? canvas.saveLayer(visible, null) : canvas.save();
        canvas.clipRect(visible);
        boolean more  = draw_view.getAsBoolean();
        if (soft > 0)
        {
            float behind = at(front - soft, length);
            float before = at(front, length);
            int   first  = out ? 0 : 0xFF000000;
            int   last   = out ? 0xFF000000 : 0;
            mask.setShader(across ? new LinearGradient(behind, 0, before, 0, first, last, Shader.TileMode.CLAMP)
                                  : new LinearGradient(0, behind, 0, before, first, last, Shader.TileMode.CLAMP));
            canvas.drawRect(visible, mask);
        }
        canvas.restoreToCount(saved);
        return more;
    }

    private boolean drawMasked(Canvas canvas, BooleanSupplier draw_view)
    {
        if (view.getWidth() == 0 || view.getHeight() == 0)
            return false;
        if (map == null)
        {
            map      = NativeCore.wipeMap(wipe, view.getWidth() / (double) view.getHeight());
            map_mask = Bitmap.createBitmap(map[0], map[1], Bitmap.Config.ARGB_8888);
            pixels   = new int[map[0] * map[1]];
        }
        float front = share * (1 + edge); // wipeProgress() of the core
        for (int i = 0; i < pixels.length; ++i)
        {
            float left  = front - map[i + 2] / 65535f;
            float fresh = left <= 0 ? 0 : left >= edge ? 1 : left / edge;
            pixels[i]   = Math.round((out ? 1 - fresh : fresh) * 255) << 24;
        }
        map_mask.setPixels(pixels, 0, map[0], 0, 0, map[0], map[1]);

        RectF   whole = new RectF(0, 0, view.getWidth(), view.getHeight());
        int     saved = canvas.saveLayer(whole, null);
        boolean more  = draw_view.getAsBoolean();
        canvas.drawBitmap(map_mask, null, whole, mask);
        canvas.restoreToCount(saved);
        return more;
    }

    /** A place on the way of the edge as coordinate of the view */
    private float at(float way, float length)
    {
        return reverse ? length - way : way;
    }
}
