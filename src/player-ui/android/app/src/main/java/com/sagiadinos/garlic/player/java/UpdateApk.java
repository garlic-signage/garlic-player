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

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Hands a downloaded APK to the garlic-launcher: since Android 11 the launcher cannot read the data directory of the
 * player, but it can read /sdcard/Download, where an app may create files without a special permission.
 *
 * Every copy gets a new name: a file of the same name that belongs to another app (browser) or to an earlier
 * installation of the player could not be overwritten. The launcher does not delete the copy, so cleanUp() does it at
 * the next start of the player and before the next copy.
 */
final class UpdateApk
{
    private static final String PREFIX = "garlic-update-";
    private static final String SUFFIX = ".apk";

    private final File folder;

    UpdateApk(File download_folder)
    {
        folder = download_folder;
    }

    /// Copies the APK and deletes the original, as the launcher did after an installation; returns the copy
    File share(File apk) throws IOException
    {
        cleanUp();
        if (!folder.isDirectory() && !folder.mkdirs())
            throw new IOException(folder + " could not be created");

        File copy = new File(folder, PREFIX + System.currentTimeMillis() + SUFFIX);
        try (InputStream in = new FileInputStream(apk); OutputStream out = new FileOutputStream(copy))
        {
            byte[] buffer = new byte[65536];
            int    read;
            while ((read = in.read(buffer)) != -1)
                out.write(buffer, 0, read);
        }
        catch (IOException e)
        {
            //noinspection ResultOfMethodCallIgnored
            copy.delete(); // no half APK, e.g. when the storage is full
            throw e;
        }
        //noinspection ResultOfMethodCallIgnored
        apk.delete();
        return copy;
    }

    /// Deletes earlier copies; those of an earlier installation of the player stay, Android does not allow it
    void cleanUp()
    {
        File[] copies = folder.listFiles((dir, name) -> name.startsWith(PREFIX) && name.endsWith(SUFFIX));
        if (copies == null)
            return;
        for (File copy : copies)
        {
            //noinspection ResultOfMethodCallIgnored
            copy.delete();
        }
    }
}
