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
package com.sagiadinos.garlic.player;

import android.os.Handler;
import android.os.Looper;

/**
 * The core (libgarlic-player.so, native/jni.cpp) in a thread of its own. Its events come as a JSON array from
 * takeEvents(), after the wake runnable ran in the UI thread. Calls into the core are posted to its thread; the
 * dialogs ask for settings and information and wait for the answer. With a launcher the core is supervised: its
 * restarts and installations come to the Supervisor in the UI thread.
 */
public final class NativeCore
{
    static
    {
        System.loadLibrary("c++_shared");
        System.loadLibrary("core");
        System.loadLibrary("garlic-player");
    }

    /** Restarts and installations of the core (task reboot, firmwareUpdate), for the launcher */
    public interface Supervisor
    {
        void reboot(String task_id);
        void installSoftware(String path);
    }

    private final Handler    ui = new Handler(Looper.getMainLooper());
    private final Runnable   wake;
    private final Supervisor supervisor;
    private long             handle;

    /**
     * wake runs in the UI thread when the core has new events. index: empty for the one of the ini; uuid: of the
     * launcher, taken only if the ini has none; launcher: "philips-FB01.09" behind the version in the user agent, empty
     * without one; supervisor: null without launcher
     */
    public NativeCore(String ini, String cache, String logs, String index, String uuid, String launcher,
                      String ca_bundle, Runnable wake, Supervisor supervisor)
    {
        this.wake       = wake;
        this.supervisor = supervisor;
        handle          = create(ini, cache, logs, index, uuid, launcher, ca_bundle, (int) System.nanoTime(),
                                 supervisor != null);
    }

    /** null, or the error text of the start */
    public String start()
    {
        String error = start(handle);
        return error.isEmpty() ? null : error;
    }

    public String takeEvents() { return takeEvents(handle); }

    public void mediaFinished(long id) { mediaFinished(handle, id); }
    public void mediaTimeLeft(long id, long left_ms) { mediaTimeLeft(handle, id, left_ms); }
    public void mediaFailed(long id, int error, String reason) { mediaFailed(handle, id, error, reason); }
    public void activated(long id) { activated(handle, id); }
    public void accessKey(char key) { accessKey(handle, key); }
    public void screenshotTaken(String path) { screenshotTaken(handle, path); }
    public void setDisplayMode(int width, int height, int refresh) { setDisplayMode(handle, width, height, refresh); }
    public void setDisplayHardware(String model, String productId, String serial, String vendor)
    {
        setDisplayHardware(handle, model, productId, serial, vendor);
    }
    /** The device as the launcher knows it (Philips over SICP), modelInfo of the system report; "" unknown */
    public void setDeviceModel(String model, String firmware) { setDeviceModel(handle, model, firmware); }
    /** Hours the screen has run (Philips over SICP), for the system report; -1 unknown */
    public void setDisplayOperatingHours(int hours) { setDisplayOperatingHours(handle, hours); }
    /** CPU temperature of the launcher (Philips: SICP sensor 1), only where the core reads none; -1 unknown */
    public void setTemperatureCpuFallback(int celsius) { setTemperatureCpuFallback(handle, celsius); }
    /** Throttling of the launcher, only where the core cannot tell it; null unknown */
    public void setThrottlingFallback(Boolean throttling)
    {
        setThrottlingFallback(handle, throttling == null ? -1 : throttling ? 1 : 0);
    }
    public void cachesCleared() { cachesCleared(handle); }
    public void playIndex(String uri) { playIndex(handle, uri); }
    public boolean applyConfiguration(String path) { return applyConfiguration(handle, path); }
    public String settings() { return settings(handle); }
    /** null, or the error text of the core */
    public String changeSettings(String json)
    {
        String error = changeSettings(handle, json);
        return error.isEmpty() ? null : error;
    }
    public String debugInfo() { return debugInfo(handle); }
    public long remainingTime(long id) { return remainingTime(handle, id); }
    /** standby_mode of the configuration: partially, deep, no_standby */
    public String standbyMode() { return standbyMode(handle); }
    public void stopPlayback() { stopPlayback(handle); }
    /** Into debug.log; from any thread, waits at most 2 s for the core thread */
    public void logWarning(String category, String message) { logWarning(handle, category, message); }

    /** Ends the core thread; the object is unusable afterwards */
    public void destroy()
    {
        if (handle == 0)
            return;
        destroy(handle);
        handle = 0;
    }

    /** From the core thread (jni.cpp) */
    @SuppressWarnings("unused")
    private void onWake()
    {
        ui.post(wake);
    }

    /** From the core thread (jni.cpp) */
    @SuppressWarnings("unused")
    private void onReboot(String task_id)
    {
        if (supervisor != null)
            ui.post(() -> supervisor.reboot(task_id));
    }

    /** From the core thread (jni.cpp) */
    @SuppressWarnings("unused")
    private void onInstall(String path)
    {
        if (supervisor != null)
            ui.post(() -> supervisor.installSoftware(path));
    }

    private native long create(String ini, String cache, String logs, String index, String uuid, String launcher,
                               String ca_bundle, int seed, boolean supervised);
    /** irisWipe, clockWipe, snakeWipe: width and height of the map, then for each point when it changes, 0 to 65535 */
    public static native char[] wipeMap(String wipe, double aspect);
    private static native String start(long handle);
    private static native String takeEvents(long handle);
    private static native void destroy(long handle);
    private static native void mediaFinished(long handle, long id);
    private static native void mediaTimeLeft(long handle, long id, long left_ms);
    private static native void mediaFailed(long handle, long id, int error, String reason);
    private static native void activated(long handle, long id);
    private static native void accessKey(long handle, char key);
    private static native void screenshotTaken(long handle, String path);
    private static native void setDisplayMode(long handle, int width, int height, int refresh);
    private static native void setDisplayHardware(long handle, String model, String productId, String serial,
                                                  String vendor);
    private static native void setDeviceModel(long handle, String model, String firmware);
    private static native void setDisplayOperatingHours(long handle, int hours);
    private static native void setTemperatureCpuFallback(long handle, int celsius);
    private static native void setThrottlingFallback(long handle, int throttling);
    private static native void cachesCleared(long handle);
    private static native void playIndex(long handle, String uri);
    private static native boolean applyConfiguration(long handle, String path);
    private static native String settings(long handle);
    private static native String changeSettings(long handle, String json);
    private static native String debugInfo(long handle);
    private static native long remainingTime(long handle, long id);
    private static native String standbyMode(long handle);
    private static native void stopPlayback(long handle);
    private static native void logWarning(long handle, String category, String message);
}
