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

import android.Manifest;
import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Color;
import android.graphics.Rect;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.content.res.Configuration;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.webkit.CookieManager;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import com.sagiadinos.garlic.player.NativeCore;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

/**
 * The Android player: Java on the core, like the sdl and the JS player. The core runs in its thread (NativeCore); its
 * events change the stage. Video and audio with the MediaPlayer of the system, web pages with the WebView of the
 * system, all as views of one hierarchy, so they stack by z-index (video in a SurfaceView behind the window, which is transparent there). Operated like every player: ten fast touches or
 * one held for 10 s open the menu, Ctrl+S, Ctrl+D, Ctrl+Q with a keyboard, other keys are access keys.
 *
 * Launcher 1.x or the Philips firmware: uuid, content URL and name only for a new player (the player keeps its own
 * settings), restarts and installations of the core, the screen at adapi:blankScreen, the configuration and index the
 * launcher sends, and that the player ended on purpose. The garlic-launcher keeps name and content URL of the player
 * for a new one (deviceSettings).
 */
public class GarlicActivity extends Activity implements Media.Reports
{
    private static final String TAG = "garlic-player";
    private static final int    STORAGE_REQUEST = 1;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ArrayDeque<JSONObject> events = new ArrayDeque<>(); // of the core, not handled yet
    private int           freezing;     // videos that become a still image, their decoder is not free yet
    private volatile Integer operating_hours;     // of the screen, from the launcher (Philips over SICP)
    private volatile Integer temperature_fallback; // a CPU temperature of the launcher, see refreshDisplayValues()
    private volatile Boolean throttling_fallback;  // throttling of the launcher, the same
    private final Runnable   display_values = this::refreshDisplayValues;
    private static final long DISPLAY_VALUES_MS = 300000L; // like the resource log of the core
    private volatile NativeCore core; // volatile: the watchdog reads it in its thread
    private Stage         stage;
    private LinearLayout  loading;
    private TextView      loading_text;
    private ProgressBar   loading_bar;
    private JSONObject    downloads    = new JSONObject();
    private boolean       media_shown;  // since the layout: "Loading" only before its first medium

    private LauncherInterface       launcher; // null without one
    private final BlankScreen       blank_screen    = new BlankScreen();
    private View                    black; // adapi:blankScreen: over stage and loading, takes the touches
    private final BroadcastReceiver config_receiver = new ConfigReceiver(this::applyConfiguration);
    private final BroadcastReceiver index_receiver  = new SmilIndexReceiver(this::playIndex);
    private final Watchdog          watchdog        = new Watchdog(this::uiHangs);

    // ten fast touches (< 500 ms apart) or one held for 10 s open the menu
    private long           released_at;
    private int            fast_touches;
    private final Runnable hold = this::openMenu;

    @Override
    protected void onCreate(Bundle state)
    {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        hideSystemBars();

        FrameLayout root = new FrameLayout(this);
        stage            = new Stage(this);
        root.addView(stage, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        root.addView(createLoading(), new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                                                                   ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        black = new View(this);
        black.setBackgroundColor(Color.BLACK);
        black.setClickable(true); // nothing of the content under it takes a touch; the menu gesture still counts
        black.setVisibility(View.GONE);
        root.addView(black, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(root);

        if (isPackageInstalled(GarlicLauncher.PACKAGE_NAME))
            launcher = new GarlicLauncher(getApplicationContext());
        else if (isPackageInstalled(PhilipsLauncher.PACKAGE_NAME))
            launcher = new PhilipsLauncher(getApplicationContext());
        blank_screen.setControl(launcher);
        register(config_receiver, ConfigReceiver.ACTION);
        register(index_receiver, SmilIndexReceiver.ACTION);
        watchdog.start();

        if (Build.VERSION.SDK_INT >= 23 && checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, STORAGE_REQUEST);
        else
            startCore(true);
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] permissions, int[] results)
    {
        super.onRequestPermissionsResult(request, permissions, results);
        if (request == STORAGE_REQUEST)
            startCore(results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED);
    }

    @Override
    protected void onDestroy()
    {
        watchdog.stop();
        ui.removeCallbacks(display_values);
        unregisterReceiver(config_receiver);
        unregisterReceiver(index_receiver);
        if (stage != null)
            stage.clearAll();
        if (core != null)
            core.destroy();
        core = null;
        super.onDestroy();
    }

    @Override
    public void onWindowFocusChanged(boolean focus)
    {
        super.onWindowFocusChanged(focus);
        if (focus)
            hideSystemBars();
    }

    private void hideSystemBars()
    {
        // the whole screen, also where navigation bar and display cutout are
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                                                         | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                                                         | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                                                         | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        if (Build.VERSION.SDK_INT >= 28)
            getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
    }

    // ------------------------------------------------------------------ core

    /**
     * Without permission for the shared storage cache and logs stay inside the app (the launcher cannot update).
     * With a launcher its device information first, in a thread: Philips answers over the SICP socket, which may not be
     * connected yet; asked again for up to 5 s like the legacy player.
     */
    private void startCore(boolean storage)
    {
        if (launcher == null)
        {
            createCore(storage);
            return;
        }
        LauncherInterface asked = launcher;
        new Thread(() -> {
            long deadline = SystemClock.uptimeMillis() + 5000;
            do
            {
                asked.fetchDeviceInformation();
                if (!asked.getUUIDFromLauncher().isEmpty())
                    break;
                SystemClock.sleep(250);
            } while (SystemClock.uptimeMillis() < deadline);
            Log.i(TAG, "launcher: " + asked.getLauncherName() + " " + asked.getLauncherVersion() + " uuid: "
                       + asked.getUUIDFromLauncher());
            operating_hours      = asked.fetchOperatingHours();
            temperature_fallback = asked.fetchTemperatureCpuFallback();
            throttling_fallback  = asked.fetchThrottlingFallback();
            ui.post(() -> createCore(storage));
        }, "launcher").start();
    }

    private void createCore(boolean storage)
    {
        if (core != null || isFinishing())
            return;
        if (!storage)
            Log.w(TAG, "no permission for the shared storage: cache and logs inside the app");
        Paths  paths = new Paths(this, storage);
        String uuid = "", launcher_agent = "";
        NativeCore.Supervisor supervisor = null;
        if (launcher != null)
        {
            LauncherInterface l = launcher;
            uuid       = l.getUUIDFromLauncher(); // only for a new player: a stored uuid stays
            // in the user agent behind the version, as the legacy player: garlic-android/2.0.0.997Lphilips-FB01.09
            launcher_agent = l.getLauncherName() + "-" + l.getLauncherVersion();
            supervisor = new NativeCore.Supervisor()
            {
                @Override
                public void reboot(String task_id)
                {
                    Log.i(TAG, "launcher: reboot " + task_id);
                    l.rebootOS(task_id);
                }

                @Override
                public void installSoftware(String path)
                {
                    Log.i(TAG, "launcher: install " + path);
                    l.installSoftware(path);
                }
            };
        }
        core = new NativeCore(paths.ini, paths.cache, paths.logs, "", uuid, launcher_agent, Paths.caBundle(this),
                              this::drain, supervisor);
        // before the start: the core takes them before its first round, in which a cached index sends the system report
        tellDisplayMode();
        if (launcher != null && launcher.getDisplayHardware() != null)
        {
            String[] hardware = launcher.getDisplayHardware();
            core.setDisplayHardware(hardware[0], hardware[1], hardware[2], hardware[3]);
        }
        if (launcher != null && launcher.getDeviceModel() != null)
        {
            String[] device = launcher.getDeviceModel();
            core.setDeviceModel(device[0], device[1]);
        }
        core.setDisplayOperatingHours(operating_hours != null ? operating_hours : -1);
        core.setTemperatureCpuFallback(temperature_fallback != null ? temperature_fallback : -1);
        core.setThrottlingFallback(throttling_fallback);
        if (launcher != null)
            ui.postDelayed(display_values, DISPLAY_VALUES_MS);
        String error = core.start();
        if (error != null)
        {
            Log.e(TAG, "garlic-player cannot start: " + error);
            showMessage("garlic-player cannot start: " + error);
            return;
        }
        if (launcher != null && core.standbyMode().equals("deep")) // before the first blankScreen of drain()
            launcher.takeOverSchedule();
        drain();
        takeLauncherDefaults();
        // without an index the settings dialog comes first, Cancel ends the player (garlic-lib)
        if (settings().optString("indexUri").isEmpty())
            Dialogs.settings(this, core, true, this::finish);
    }

    /**
     * The player keeps its own settings. Of the launcher only for a new player: its content URL without one of the
     * player, its name while the player has the one made from its uuid. Like the SDL player with a supervisor. After an
     * update of launcher 1.x with player 1.x the ini already has the content URL of the launcher.
     */
    private void takeLauncherDefaults()
    {
        if (launcher == null)
            return;
        JSONObject next    = settings();
        String     uuid    = next.optString("uuid");
        String     url     = launcher.getContentUrlFromLauncher();
        String     name    = launcher.getPlayerNameFromLauncher();
        boolean    changed = false;
        try
        {
            if (next.optString("indexUri").isEmpty() && !url.isEmpty())
            {
                next.put("indexUri", url);
                changed = true;
            }
            if (!name.isEmpty() && next.optString("playerName").equals(uuid.substring(uuid.lastIndexOf('-') + 1)))
            {
                next.put("playerName", name);
                changed = true;
            }
        }
        catch (JSONException ignored)
        {
        }
        if (!changed)
            return;
        String error = core.changeSettings(next.toString());
        if (error != null)
            Log.w(TAG, "defaults of the launcher not taken: " + error);
    }

    private JSONObject settings()
    {
        try
        {
            return new JSONObject(core.settings());
        }
        catch (JSONException error)
        {
            return new JSONObject();
        }
    }

    /** The events of the core, in the UI thread after its wake */
    private void drain()
    {
        if (core == null)
            return;
        try
        {
            JSONArray taken = new JSONArray(core.takeEvents());
            for (int i = 0; i < taken.length(); ++i)
                events.add(taken.getJSONObject(i));
        }
        catch (JSONException error)
        {
            Log.e(TAG, "events of the core: " + error.getMessage());
        }
        handleEvents();
    }

    /**
     * All events in their order. While a video becomes a still image (fill) the others wait, a few frames: the next
     * video must not start before the decoder is free, many devices have only one. Further freezes run beside it.
     */
    private void handleEvents()
    {
        while (core != null && !events.isEmpty())
        {
            if (freezing > 0 && !events.peek().optString("type").equals("freeze"))
                return; // goes on in frozen()
            try
            {
                handle(events.remove());
            }
            catch (JSONException error)
            {
                Log.e(TAG, "event of the core: " + error.getMessage());
            }
        }
        if (core == null || freezing > 0)
            return;
        stage.settle();
        updateLoading();
    }

    private void frozen()
    {
        --freezing;
        ui.post(this::handleEvents); // not inside the loop above
    }

    @Override
    public void pictureShown()
    {
        ui.post(() -> {
            if (core != null && freezing == 0)
                stage.settle();
        });
    }

    private void handle(JSONObject event) throws JSONException
    {
        long id = event.optLong("id");
        switch (event.getString("type"))
        {
            case "layout":
                stage.newLayout(event);
                media_shown = false; // a new playlist may wait for its files again
                break;
            case "background": stage.backgroundImage(event.optString("src"), event.optString("path")); break;
            case "start": start(event); break;
            case "fadeOut":
                for (Stage.Region region : stage.regions())
                    region.fadeOut(id);
                break;
            case "freeze":
                for (Stage.Region region : stage.regions())
                    if (region.find(id) != null)
                    {
                        ++freezing;
                        region.freeze(id, this::frozen);
                    }
                break;
            case "stop":
                blank_screen.end(id);
                updateBlack();
                stage.stop(id);
                break;
            case "repeat":
                forEach(id, Media::clearTint);
                forEach(id, Media::replay);
                break;
            case "pause":
                for (Stage.Region region : stage.regions())
                {
                    Media medium = region.find(id);
                    if (medium != null)
                    {
                        medium.pause();
                        region.update();
                    }
                }
                break;
            case "resume":
                for (Stage.Region region : stage.regions())
                {
                    Media medium = region.find(id);
                    if (medium != null)
                    {
                        medium.resume();
                        region.raise(medium);
                    }
                }
                break;
            case "clearCaches": clearCaches(event.optBoolean("web")); break;
            case "screenshot": screenshot(event.optString("path")); break;
            case "screenPower": // REST hardware/display: only through the launcher
                if (launcher == null)
                    Log.i(TAG, "hardware/display: no launcher, the screen stays as it is");
                else if (event.optBoolean("on", true))
                    launcher.setScreenOn();
                else
                    launcher.setScreenOff();
                break;
            case "downloads": downloads = event; break;
            case "deviceSettings":
                if (!event.isNull("volume"))
                    setMasterVolume(event.getInt("volume"));
                if (launcher == null)
                    break;
                if (!event.isNull("brightness"))
                    launcher.setBrightness(event.getInt("brightness"));
                launcher.setPlayerName(event.optString("playerName"));
                launcher.setContentUrl(event.optString("indexUri"));
                break;
            default: break;
        }
    }

    private interface Action { void run(Media medium); }

    private void forEach(long id, Action action)
    {
        for (Stage.Region region : stage.regions())
        {
            Media medium = region.find(id);
            if (medium != null)
                action.run(medium);
        }
    }

    /** One medium per region of the instance; only the first reports to the core */
    private void start(JSONObject event) throws JSONException
    {
        long    id      = event.getLong("id");
        String  kind    = event.getString("kind");
        String  source  = event.optString("source");
        String  label   = event.optString("label");
        if (kind.equals("command")) // garlic-lib only knew adapi:blankScreen, which needs the launcher
        {
            if (source.equalsIgnoreCase("adapi:blankScreen"))
            {
                blank_screen.begin(id, core.standbyMode(), () -> core.remainingTime(id));
                updateBlack();
            }
            else
            {
                Log.w(TAG, "unknown command " + source);
                mediaFailed(id, Media.OPEN, "unknown command " + source);
            }
            return;
        }
        JSONArray regions = event.optJSONArray("regions");
        boolean   primary = true;
        for (int i = 0; regions != null && i < regions.length(); ++i)
        {
            JSONObject   definition = regions.getJSONObject(i);
            Stage.Region region     = stage.region(definition.getInt("index"));
            if (region == null)
                continue;
            if (!kind.equals("web") && !kind.equals("brush") && Media.missing(source))
            {
                if (primary)
                    mediaFailed(id, Media.NOT_AVAILABLE, "missing in the cache"); // one report per instance
                primary = false;
                continue;
            }
            String fit   = definition.optString("fit");
            String align = definition.optString("align");
            Media  medium;
            switch (kind)
            {
                case "image": medium = new Media.Image(this, id, label, primary, this, source, fit, align); break;
                case "video":
                case "audio":
                    medium = new Media.AudioVideo(this, id, kind, label, primary, this, source, fit, align,
                                                  definition.optDouble("volume", 1));
                    break;
                case "web": medium = new Media.Web(this, id, label, primary, this, source); break;
                case "brush":
                    medium = new Media.Brush(this, id, label, primary, this,
                                             event.isNull("color") ? null : (int) event.optLong("color"));
                    break;
                default: continue;
            }
            primary = false;
            medium.trans_in  = event.optLong("transIn");
            medium.trans_out = event.optLong("transOut");
            medium.trans_in_color  = event.isNull("transInColor") ? null : (int) event.optLong("transInColor");
            medium.trans_out_color = event.isNull("transOutColor") ? null : (int) event.optLong("transOutColor");
            medium.trans_in_wipe   = event.optString("transInWipe");
            medium.trans_out_wipe  = event.optString("transOutWipe");
            medium.trans_in_edge   = (float) definition.optDouble("transInEdge", 0);
            medium.trans_out_edge  = (float) definition.optDouble("transOutEdge", 0);
            region.add(medium);
            medium.start();
        }
    }

    /// The screen, for hdmiOutput of the reports ("1920x1080p-60"): the real size, not the one without system bars
    private void tellDisplayMode()
    {
        if (core == null)
            return;
        Display        display = getWindowManager().getDefaultDisplay();
        DisplayMetrics metrics = new DisplayMetrics();
        display.getRealMetrics(metrics);
        core.setDisplayMode(metrics.widthPixels, metrics.heightPixels, Math.round(display.getRefreshRate()));
    }

    @Override
    public void onConfigurationChanged(Configuration changed)
    {
        super.onConfigurationChanged(changed);
        tellDisplayMode(); // rotation, another resolution
    }

    @Override
    public void finished(long id)
    {
        if (core != null)
            core.mediaFinished(id);
    }

    @Override
    public void timeLeft(long id, long left_ms)
    {
        if (core != null)
            core.mediaTimeLeft(id, left_ms);
    }

    @Override
    public void failed(long id, int error, String reason)
    {
        mediaFailed(id, error, reason);
    }

    private void mediaFailed(long id, int error, String reason)
    {
        if (core != null)
            core.mediaFailed(id, error, reason);
    }

    // ------------------------------------------------------------------ launcher

    /**
     * audio/volume of the configuration, 0…100: the media volume of the system (STREAM_MUSIC), with or without
     * launcher. Videos, audios and web pages play on it; the soundLevel of a medium is a factor below it. Devices with
     * a fixed volume (often HDMI boxes) ignore it.
     */
    private void setMasterVolume(int percent)
    {
        AudioManager audio = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        if (audio == null)
            return;
        if (audio.isVolumeFixed())
        {
            Log.w(TAG, "master volume " + percent + " %: the device has a fixed volume");
            return;
        }
        int max   = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
        int level = Math.round(max * Math.max(0, Math.min(100, percent)) / 100f);
        try
        {
            audio.setStreamVolume(AudioManager.STREAM_MUSIC, level, 0);
            Log.i(TAG, "master volume " + percent + " % = " + level + " of " + max);
        }
        catch (SecurityException refused) // do not disturb may refuse it
        {
            Log.w(TAG, "master volume not set: " + refused.getMessage());
        }
    }

    /** A configuration.xml the launcher sends, e.g. from a USB stick; also without a found launcher (legacy player) */
    private void applyConfiguration(String path)
    {
        if (core == null)
        {
            Log.w(TAG, "broadcast before the start, not taken: " + path);
            return;
        }
        if (!core.applyConfiguration(path))
            Log.w(TAG, "configuration not applied: " + path);
    }

    /** A SMIL index the launcher found, e.g. on a USB stick: played from now on */
    private void playIndex(String path)
    {
        if (core == null)
        {
            Log.w(TAG, "broadcast before the start, not taken: " + path);
            return;
        }
        core.playIndex(path);
    }

    /** Ends the player on purpose (menu, keys, debug dialog): the launcher shall not start it again */
    private void quit()
    {
        if (launcher != null)
            launcher.closedCorrectly();
        finishAndRemoveTask();
    }

    /**
     * In the thread of the watchdog: the UI thread has not run for 30 s. Into debug.log and logcat, then the device
     * restarts through the launcher; a new player would only hang again in the same media server. Without a launcher
     * only the log.
     */
    private void uiHangs()
    {
        String message = "UI thread hangs for " + Watchdog.TIMEOUT_MS / 1000 + " s, "
                         + (launcher != null ? "restart of the device" : "no launcher, no restart") + ": "
                         + Watchdog.uiStack();
        Log.e(TAG, message);
        NativeCore c = core;
        if (c != null)
            c.logWarning("Watchdog", message);
        if (launcher != null)
            launcher.rebootOS("Watchdog");
    }

    /** Android 13+ asks for the flag; the broadcasts of the launcher come from another app */
    private void register(BroadcastReceiver receiver, String action)
    {
        IntentFilter filter = new IntentFilter(action);
        if (Build.VERSION.SDK_INT >= 33)
            registerReceiver(receiver, filter, Context.RECEIVER_EXPORTED);
        else
            registerReceiver(receiver, filter);
    }

    private boolean isPackageInstalled(String name)
    {
        try
        {
            getPackageManager().getPackageInfo(name, 0);
            return true;
        }
        catch (PackageManager.NameNotFoundException error)
        {
            return false;
        }
    }

    // ------------------------------------------------------------------ tasks

    /** clear_webcache: the whole profile of the WebView (cache, cookies, local storage), then the core goes on */
    private void clearCaches(boolean web)
    {
        if (web)
        {
            WebStorage.getInstance().deleteAllData();
            CookieManager.getInstance().removeAllCookies(null);
            CookieManager.getInstance().flush();
            WebView temporary = new WebView(this);
            temporary.clearCache(true);
            temporary.destroy();
        }
        core.cachesCleared();
    }

    /**
     * The screen as JPEG with quality 60 (garlic-lib). The videos lie in SurfaceViews behind the window: their frames
     * (PixelCopy, asynchronous) go first, the drawn window over them; it is transparent where a video shows, so what
     * lies over a video stays over it.
     */
    private void screenshot(String path)
    {
        View   root   = stage.getRootView();
        int    width  = Math.max(1, root.getWidth());
        int    height = Math.max(1, root.getHeight());
        Bitmap window = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        root.draw(new Canvas(window));

        Bitmap screen = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(screen);
        canvas.drawColor(Color.BLACK);
        List<SurfaceView> videos = new ArrayList<>();
        collectVideos(stage, videos);
        copyVideos(videos, 0, canvas, () -> {
            canvas.drawBitmap(window, 0, 0, new Paint());
            window.recycle();
            try (FileOutputStream out = new FileOutputStream(path))
            {
                screen.compress(Bitmap.CompressFormat.JPEG, 60, out);
            }
            catch (IOException error)
            {
                Log.w(TAG, "screenshot: " + error.getMessage());
            }
            screen.recycle();
            if (core != null)
                core.screenshotTaken(path);
        });
    }

    private void collectVideos(View view, List<SurfaceView> videos)
    {
        if (view instanceof SurfaceView && view.isShown() && view.getWidth() > 0 && view.getHeight() > 0)
            videos.add((SurfaceView) view);
        else if (view instanceof ViewGroup)
            for (int i = 0; i < ((ViewGroup) view).getChildCount(); ++i)
                collectVideos(((ViewGroup) view).getChildAt(i), videos);
    }

    /** One video after the other into the canvas at its place in the window, then done */
    private void copyVideos(List<SurfaceView> videos, int index, Canvas canvas, Runnable done)
    {
        if (index >= videos.size())
        {
            done.run();
            return;
        }
        SurfaceView video = videos.get(index);
        Bitmap      frame = Bitmap.createBitmap(video.getWidth(), video.getHeight(), Bitmap.Config.ARGB_8888);
        try
        {
            PixelCopy.request(video, frame, result -> {
                if (result == PixelCopy.SUCCESS)
                {
                    int[] at = new int[2];
                    video.getLocationInWindow(at);
                    canvas.drawBitmap(frame, at[0], at[1], null);
                }
                frame.recycle();
                copyVideos(videos, index + 1, canvas, done);
            }, ui);
        }
        catch (IllegalArgumentException error) // the surface is gone (the video just ended)
        {
            frame.recycle();
            copyVideos(videos, index + 1, canvas, done);
        }
    }

    // ------------------------------------------------------------------ loading

    private View createLoading()
    {
        Context ui      = Dialogs.scaled(this); // the size of the dialogs, like the sdl player
        float   density = ui.getResources().getDisplayMetrics().density;
        loading = new LinearLayout(ui);
        loading.setOrientation(LinearLayout.VERTICAL);
        loading.setGravity(Gravity.CENTER_HORIZONTAL);
        loading_text = new TextView(ui);
        loading_text.setTextColor(Color.rgb(232, 232, 235));
        loading_text.setTextSize(20);
        loading_text.setGravity(Gravity.CENTER);
        loading.addView(loading_text, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                                                    ViewGroup.LayoutParams.WRAP_CONTENT));
        loading_bar = new ProgressBar(ui, null, android.R.attr.progressBarStyleHorizontal);
        loading_bar.setMax(1000);
        loading.addView(loading_bar, new LinearLayout.LayoutParams(Math.round(400 * density), Math.round(12 * density)));
        loading.setVisibility(View.GONE);
        return loading;
    }

    /**
     * Like the sdl and the JS player: "Loading 1 / 7" while the media download and no medium was shown since the
     * layout; the bar follows the bytes of the first download, so it moves at once. Gone with the first medium.
     */
    private void updateLoading()
    {
        if (stage.showsMedia())
            media_shown = true;
        long total = downloads.optLong("total");
        if (total == 0 || media_shown)
        {
            loading.setVisibility(View.GONE);
            return;
        }
        long done        = downloads.optLong("done");
        long bytes_done  = downloads.optLong("bytesDone");
        long bytes_total = downloads.optLong("bytesTotal");
        loading_text.setText("Loading " + Math.min(done + 1, total) + " / " + total);
        double fraction = bytes_total > 0 ? (double) bytes_done / bytes_total : (double) done / total;
        loading_bar.setProgress((int) Math.round(1000 * Math.min(fraction, 1)));
        loading.setVisibility(View.VISIBLE);
    }

    private void showMessage(String text)
    {
        loading_text.setText(text);
        loading_bar.setVisibility(View.GONE);
        loading.setVisibility(View.VISIBLE);
    }

    /**
     * Operating hours, the fallback CPU temperature and throttling again, every 5 minutes like the resource log of the
     * core, in a thread: the launcher waits for the answers. Model, firmware and the screen too, asked again while
     * model or firmware are missing.
     */
    private void refreshDisplayValues()
    {
        LauncherInterface asked = launcher;
        new Thread(() -> {
            String[] device = asked.getDeviceModel();
            if (device != null && (device[0].isEmpty() || device[1].isEmpty()))
            {
                asked.fetchDeviceInformation(); // SICP did not answer before the start
                device = asked.getDeviceModel();
            }
            String[] model   = device;
            String[] display = asked.getDisplayHardware(); // model and serial of the same answers
            Integer hours   = asked.fetchOperatingHours();
            Integer celsius    = asked.fetchTemperatureCpuFallback();
            Boolean throttling = asked.fetchThrottlingFallback();
            ui.post(() -> {
                operating_hours      = hours;
                temperature_fallback = celsius;
                throttling_fallback  = throttling;
                if (core != null)
                {
                    core.setDisplayOperatingHours(hours != null ? hours : -1);
                    core.setTemperatureCpuFallback(celsius != null ? celsius : -1);
                    core.setThrottlingFallback(throttling);
                    if (model != null)
                        core.setDeviceModel(model[0], model[1]);
                    if (display != null)
                        core.setDisplayHardware(display[0], display[1], display[2], display[3]);
                }
            });
        }, "display values").start();
        ui.postDelayed(display_values, DISPLAY_VALUES_MS);
    }

    /** Black over the whole screen while an adapi:blankScreen runs */
    private void updateBlack()
    {
        black.setVisibility(blank_screen.covers() ? View.VISIBLE : View.GONE);
    }

    // ------------------------------------------------------------------ input

    @Override
    public boolean dispatchTouchEvent(MotionEvent event)
    {
        switch (event.getActionMasked())
        {
            case MotionEvent.ACTION_DOWN:
                long now = SystemClock.uptimeMillis();
                fast_touches = now - released_at < 500 ? fast_touches + 1 : 1;
                ui.removeCallbacks(hold);
                ui.postDelayed(hold, 10000); // holding is meant for interactive content
                if (fast_touches >= 10)
                {
                    fast_touches = 0;
                    ui.removeCallbacks(hold);
                    openMenu();
                }
                break;
            case MotionEvent.ACTION_UP:
                released_at = SystemClock.uptimeMillis();
                ui.removeCallbacks(hold);
                activate(event.getX(), event.getY());
                break;
            case MotionEvent.ACTION_CANCEL:
                ui.removeCallbacks(hold);
                break;
            default: break;
        }
        return super.dispatchTouchEvent(event);
    }

    /** A touch on a region activates its top medium (activateEvent of the SMIL) */
    private void activate(float x, float y)
    {
        if (core == null || blank_screen.covers())
            return;
        Stage.Region hit = null;
        for (int i = stage.getChildCount() - 1; i >= 0 && hit == null; --i)
        {
            View child = stage.getChildAt(i);
            if (child instanceof Stage.Region && ((Stage.Region) child).topMedium() != null)
            {
                Rect place = new Rect();
                child.getHitRect(place);
                if (place.contains((int) x, (int) y))
                    hit = (Stage.Region) child;
            }
        }
        if (hit != null)
            core.activated(hit.topMedium().id);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event)
    {
        if (event.getAction() != KeyEvent.ACTION_DOWN || core == null)
            return super.dispatchKeyEvent(event);
        if (event.isCtrlPressed())
        {
            switch (event.getKeyCode())
            {
                case KeyEvent.KEYCODE_S: openSettings(); return true;
                case KeyEvent.KEYCODE_D: openDebug(); return true;
                case KeyEvent.KEYCODE_Q: quit(); return true;
                default: return super.dispatchKeyEvent(event);
            }
        }
        int character = event.getUnicodeChar();
        if (character > 32 && character < 127 && !event.isAltPressed())
        {
            core.accessKey((char) character);
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private void openMenu()
    {
        fast_touches = 0;
        Dialogs.menu(this, this::openSettings, this::openDebug, this::quit);
    }

    private void openSettings()
    {
        if (core != null)
            Dialogs.settings(this, core, false, null);
    }

    private void openDebug()
    {
        if (core != null)
            Dialogs.debug(this, core, stage::playing, launcher);
    }
}
