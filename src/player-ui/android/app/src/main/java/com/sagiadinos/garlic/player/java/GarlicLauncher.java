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

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * garlic-launcher 1.x: commands as broadcasts, device information from its ContentProvider. The broadcasts give no
 * answer. The names of actions and extras must stay as they are.
 *
 * The player keeps its own settings; the launcher keeps a copy of name and content URL for a new player (after a new
 * installation or deleted app data), see GarlicActivity.takeLauncherDefaults(). Brightness, name and content URL go to
 * the launcher one value at a time like to the Philips firmware: as a configuration.xml with only that prop, over
 * call("apply_config") of the SettingsProvider; the launcher applies only the props the XML has. Only what differs
 * from the launcher. The master volume the player sets itself. A launcher without apply_config: only logged.
 *
 * Unlike the legacy player the broadcasts name the package of the launcher: its CommandReceiver and
 * InstallAppReceiver are declared in its manifest, and Android 8+ does not deliver implicit broadcasts to them.
 *
 * Temperature and throttling from the keys temperature_cpu ("47") and throttling ("true"/"false") of the
 * ContentProvider, when the launcher has them; it can read them as device owner (HardwarePropertiesManager).
 */
public class GarlicLauncher implements LauncherInterface
{
    public static final String PACKAGE_NAME = "com.sagiadinos.garlic.launcher";

    private static final String TAG           = "GarlicLauncher";
    private static final String PROVIDER_NAME = PACKAGE_NAME + ".SettingsProvider";
    private static final String RECEIVER      = PACKAGE_NAME + ".receiver.";

    private final Context context;
    private final UpdateApk update_apk;
    private final ExecutorService provider_calls = Executors.newSingleThreadExecutor(); // in order, not in the UI thread
    private String content_url      = ""; // of the launcher, then the last one sent
    private String player_name      = ""; // the same; launcher 1.x has none
    private Integer brightness;           // the last one sent
    private String uuid             = "";
    private String launcher_version = "";
    private volatile Integer temperature;
    private volatile Boolean throttling;
    private volatile boolean thermal_unknown;     // the launcher has neither key: not asked again
    private volatile boolean temperature_unknown; // no temperature_cpu: not asked again until the next start
    private volatile boolean throttling_unknown;  // no throttling: the same
    private volatile boolean thermal_asking;

    public GarlicLauncher(Context c)
    {
        context    = c;
        update_apk = new UpdateApk(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS));
        provider_calls.execute(update_apk::cleanUp); // the copy of the last update
    }

    @Override
    public String getLauncherName()
    {
        return "garlic";
    }

    @Override
    public void fetchDeviceInformation()
    {
        content_url      = askProvider("smil_content_url");
        player_name      = askProvider("player_name");
        uuid             = askProvider("uuid");
        launcher_version = askProvider("launcher_version");
    }

    @Override
    public String getContentUrlFromLauncher()
    {
        return content_url;
    }

    @Override
    public String getPlayerNameFromLauncher()
    {
        return player_name;
    }

    @Override
    public String getUUIDFromLauncher()
    {
        return uuid;
    }

    @Override
    public String getLauncherVersion()
    {
        return launcher_version;
    }

    @Override
    public String[] getDisplayHardware()
    {
        return null; // the box does not know the screen
    }

    @Override
    public String[] getDeviceModel()
    {
        return null;
    }

    /// In a thread: the dialog asks every second from the UI thread
    @Override
    public void fetchThermal()
    {
        if (thermal_unknown || thermal_asking)
            return;
        thermal_asking = true;
        new Thread(() -> {
            Integer cpu      = askTemperature();
            Boolean throttle = askThrottling();
            thermal_unknown  = cpu == null && throttle == null;
            thermal_asking   = false;
        }, "launcher thermal").start();
    }

    @Override
    public Integer getTemperatureCpu()
    {
        return temperature;
    }

    @Override
    public Boolean getThrottling()
    {
        return throttling;
    }

    @Override
    public void setScreenOff()
    {
        sendCommand(command("screen_off"));
    }

    @Override
    public void setScreenOn()
    {
        sendCommand(command("screen_on"));
    }

    @Override
    public void activateDeepStandBy(String seconds_to_wakeup)
    {
        Intent intent = command("deep_standby");
        intent.putExtra("seconds_to_wakeup", seconds_to_wakeup);
        sendCommand(intent);
    }

    @Override
    public Integer fetchOperatingHours()
    {
        return null; // launcher 1.x does not know the screen
    }

    /**
     * temperature_cpu of the ContentProvider, the same as getTemperatureCpu(), for the core: there only where it reads
     * none itself (the launcher reads it as device owner, the player usually cannot). The information dialog shows the
     * one of the launcher first, as before. Asked directly: the caller is a thread of its own.
     */
    @Override
    public Integer fetchTemperatureCpuFallback()
    {
        return askTemperature();
    }

    @Override
    public Boolean fetchThrottlingFallback()
    {
        return askThrottling();
    }

    /// throttling of the ContentProvider; an empty answer like askTemperature(): not asked again until the next start
    private Boolean askThrottling()
    {
        if (throttling_unknown)
            return null;
        String throttle = askProvider("throttling");
        throttling      = throttle.isEmpty() ? null : Boolean.valueOf(throttle.trim());
        if (throttle.isEmpty())
        {
            throttling_unknown = true;
            Log.i(TAG, "SettingsProvider has no throttling, not asked again");
        }
        return throttling;
    }

    /**
     * temperature_cpu of the ContentProvider. An empty answer (an older launcher without the key, no provider, no
     * permission) is remembered like NAV of SICP: not asked again until the next start, logged once.
     */
    private Integer askTemperature()
    {
        if (temperature_unknown)
            return null;
        String cpu = askProvider("temperature_cpu");
        try
        {
            temperature = cpu.isEmpty() ? null : Integer.valueOf(cpu.trim());
        }
        catch (NumberFormatException e)
        {
            temperature = null;
        }
        if (cpu.isEmpty())
        {
            temperature_unknown = true;
            Log.i(TAG, "SettingsProvider has no temperature_cpu, not asked again");
        }
        return temperature;
    }

    @Override
    public void deepStandbyEnded()
    {
        // launcher 1.x wakes the device itself
    }

    @Override
    public void takeOverSchedule()
    {
        // launcher 1.x has no schedule of its own
    }

    @Override
    public void rebootOS(String task_id)
    {
        Intent intent = command("reboot");
        intent.putExtra("task_id", task_id);
        sendCommand(intent);
    }

    /// The launcher gets a copy in /sdcard/Download, see UpdateApk; copied in the thread of the provider calls
    @Override
    public void installSoftware(String apk_path)
    {
        provider_calls.execute(() -> {
            String path = apk_path;
            try
            {
                path = update_apk.share(new File(apk_path)).getAbsolutePath();
            }
            catch (IOException e) // the launcher can still read the original up to Android 10
            {
                Log.w(TAG, "update not copied to the download folder: " + e.getMessage());
            }
            Intent intent = new Intent(RECEIVER + "InstallAppReceiver");
            intent.putExtra("apk_path", path);
            sendCommand(intent);
        });
    }

    @Override
    public void closedCorrectly()
    {
        Intent intent = new Intent(RECEIVER + "PlayerClosedReceiver");
        intent.addFlags(Intent.FLAG_INCLUDE_STOPPED_PACKAGES);
        sendCommand(intent);
    }

    @Override
    public void setBrightness(int percent)
    {
        if (brightness != null && brightness == percent)
            return;
        brightness = percent;
        applyConfig("display.brightness", String.valueOf(percent));
    }

    @Override
    public void setPlayerName(String name)
    {
        if (name.isEmpty() || name.equals(player_name))
            return;
        player_name = name;
        applyConfig("info.playerName", name);
    }

    @Override
    public void setContentUrl(String url)
    {
        if (url.isEmpty() || url.equals(content_url))
            return;
        content_url = url;
        applyConfig("content.serverUrl", url);
    }

    /// A configuration.xml with only this prop to the SettingsProvider, in the thread of the provider calls
    private void applyConfig(String name, String value)
    {
        String xml = "<configuration xmlns=\"http://schemas.adfotain.org/config-1.0\"><userPref><prop name=\"" + name
                     + "\" value=\"" + escape(value) + "\"/></userPref></configuration>";
        provider_calls.execute(() -> {
            Uri uri = Uri.parse("content://" + PROVIDER_NAME);
            try
            {
                Bundle answer = context.getContentResolver().call(uri, "apply_config", xml, null);
                String result = answer != null ? answer.getString("result") : null;
                if ("accepted".equals(result))
                    Log.i(TAG, "SettingsProvider: " + name + " = " + value);
                else
                    Log.w(TAG, "SettingsProvider: " + name + " not taken: " + result);
            }
            catch (RuntimeException e) // no provider, no permission, an older launcher without apply_config
            {
                Log.w(TAG, "SettingsProvider: " + name + " not sent: " + e.getMessage());
            }
        });
    }

    /// For an attribute value
    private static String escape(String text)
    {
        return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;");
    }

    private Intent command(String name)
    {
        Intent intent = new Intent(RECEIVER + "CommandReceiver");
        intent.putExtra("command", name);
        return intent;
    }

    private void sendCommand(Intent intent)
    {
        intent.setPackage(PACKAGE_NAME);
        context.sendBroadcast(intent);
    }

    /// content://com.sagiadinos.garlic.launcher.SettingsProvider/<key>, the first column of the first row
    private String askProvider(String key)
    {
        ContentResolver resolver = context.getContentResolver();
        Uri uri = Uri.parse("content://" + PROVIDER_NAME).buildUpon().appendPath(key).build();
        try (Cursor cursor = resolver.query(uri, null, null, null, null))
        {
            if (cursor != null && cursor.moveToFirst())
            {
                String value = cursor.getString(0);
                return value != null ? value : "";
            }
        }
        catch (RuntimeException e) // no provider, no permission, an older launcher without the key
        {
            Log.w(TAG, "SettingsProvider " + key + ": " + e.getMessage());
        }
        return "";
    }
}
