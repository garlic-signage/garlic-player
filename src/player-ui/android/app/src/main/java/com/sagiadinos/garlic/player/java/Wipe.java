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
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;

import java.util.function.BooleanSupplier;

/**
 * barWipe: an edge goes over a view, which is cut off behind it (out) or before it. The region draws the view with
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

    Wipe(View view, String wipe, float edge, boolean out, long duration, Runnable done)
    {
        this.view = view;
        this.edge = Math.max(0, edge);
        this.out  = out;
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

    /** A place on the way of the edge as coordinate of the view */
    private float at(float way, float length)
    {
        return reverse ? length - way : way;
    }
}
