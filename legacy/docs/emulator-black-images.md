# Black Images in the Android Emulator

garlic-player 1.0 shows videos and widgets in the emulator, but images stay
black.

Seen on 2026-12-28 with emulator 36.6.11 on a Mac (Apple M4 Pro) and an
Android 13 arm64 image.

---

## Cause

It is a bug of the emulator, not of the player or the launcher.

Qt can hand images to the graphics card in the color format BGRA (blue first
instead of red) if the system offers it. The emulator offers it, but fails with
it on the graphics card of the Mac. Android gets no error, the image is just
black. The log of the emulator shows:

```
glTexImage2D: got err :( 0x500 internal 0x80e1 format 0x80e1 type 0x1401
```

With software graphics BGRA works.

---

## Solution

Both settings are needed:

1. Android Studio → Device Manager → Edit → Additional settings →
   **Graphics acceleration: Software**.
2. In `AVD.conf` in the directory of the emulator, e.g.
   `~/.android/avd/garlic-device.avd/AVD.conf`:

   ```
   [set]
   glesBackendPreference=0
   ```

`AVD.conf` holds the emulator's own settings and overrides the Device Manager.
With `glesBackendPreference=6` the emulator uses the graphics card of the Mac,
whatever the Device Manager says. `0` means automatic: the setting of the Device
Manager counts.

Stop the emulator in the Device Manager before editing the file, and start it
again afterwards. Restarting only Android inside the emulator is not enough, the
graphics mode is read when the emulator itself starts.

---

## Check

The emulator writes the active mode to its log at the start (Android Studio:
Help → Show Log in Finder, `idea.log`):

| Log | Images |
| --- | --- |
| `gles_mode_selected:swangle` | ok |
| `gles_mode_selected:host` | black |
