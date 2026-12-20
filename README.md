# Gamepad launcher for the Orange Pi 5 Plus

Turn the Pi on and the TV shows the programs in this drive's `apps` folder. Choose one with a gamepad.
No internet, mouse or keyboard is needed, and nothing is downloaded at any point.

## 1. Choose the right system image

Use an official Orange Pi 5 Plus **Debian or Ubuntu desktop** image with **`linux5.10`** in its file name.

- **Desktop**, because most graphical programs need Xorg, which server images leave out.
  The launcher skips the desktop itself.
- **Linux 5.10**, because in Orange Pi's published settings for the 6.1 kernel, support for exFAT drives
  (how this drive is formatted) and Xbox-type gamepads is turned off. The installer checks this and tells you.

## 2. Install

Do this once, either way. Plug this drive into whichever machine you run the installer on.

**From a Linux PC, with no keyboard on the Pi.** Write the image to the Pi's SD card, then mount the card's
main partition (the one containing `etc`, `home` and `usr`). In a terminal opened in this drive's folder, run:

    sudo bash launcher/install.sh --root /path/to/the/card

Unmount the card and put it in the Pi.

**On the Pi itself,** with a keyboard or over SSH. Open a terminal in this drive's folder and run:

    sudo bash launcher/install.sh
    sudo reboot

After that, leave this drive and the gamepad plugged into the Pi and just switch it on.

The Pi looks for this particular drive. If you reformat it or move to another drive, run the installer again
from the new one. To remove the launcher, run the same command with `--uninstall` added.

## 3. Add apps

Each app is a folder inside `apps`. Copy `apps/system-info` as a starting point:

    apps/
      my-game/
        app.conf
        cover.png
        my-game.arm64

`app.conf` is a plain text file:

    name = My Game
    description = One or two sentences shown under the picture.
    image = cover.png
    run = my-game.arm64 --fullscreen

| Line | Meaning |
|---|---|
| `name`, `description` | Text shown on the TV |
| `image` | PNG or JPG. 16:9 fills the card (1280x720 is plenty); square icons also work |
| `run` | The program in this folder, plus any options. It must keep running until the app is finished |
| `display` | Optional; see below |

`display` can be:

- `auto` (the default): opens the app in Xorg if the Pi has it, otherwise directly on the screen
- `x11`: always use Xorg
- `kms`: directly on the screen, for programs that support it (many SDL2 games do)
- `terminal`: a text program

Programs must be built for **Linux ARM64** (also called aarch64). Ordinary PC Linux and Windows programs will not run.
An offline Pi cannot fetch missing libraries, so prefer AppImages or programs that ship with everything they need.

To check your apps on the Pi before rebooting: `/opt/pi-launcher/pi-launcher . --list`, run in this drive's folder.

## 4. Controls

| Button | Action |
|---|---|
| D-pad or left stick | Move. L and R jump four at a time |
| A | Open |
| Start | Shut down or restart |
| **Hold Select + Start, about 2 seconds** | Close the running app, even if it is frozen |

Use Start > Shut down before switching off at the wall, so the drive is not damaged.

## Draw

A paint program for the gamepad, in `apps/draw`.

| Button | Action |
|---|---|
| Stick | Move the brush. The D-pad moves slowly, for detail |
| Hold A / hold B | Draw / erase |
| X / Y | Undo / fill the area under the brush |
| L and R | Brush size |
| LT and RT | Colour |
| Start | Menu: redo, new drawing, my drawings, quit |

Pictures save by themselves, and Draw reopens the newest one. They are ordinary PNG files in `apps/draw/drawings`
on this drive, so you can copy or delete them on a PC. `apps/draw/src` holds the source.

## Try it on a PC

On the PC this was made on, plug in a controller, then run this from the drive's folder (no sudo):

    bash launcher/test-vm/run.sh

A window opens with the launcher running in a virtual machine. Add `--fullscreen` for full screen, `--list` to see
controllers, or `--controller /dev/input/eventN` to pick one. The controller works only in the window until it closes.
To finish, close the window or choose Start > Shut down.

It uses copies, so drawings made there are not kept. It is a PC, not a Pi: the launcher, Draw and script apps run, but
other ARM64 apps show "built for a different processor". Sound, speed and the Pi's drivers can only be checked on the Pi.

## If something goes wrong

- **"Connect a gamepad" stays on screen:** the system has no driver for the pad. Try its D-input, PC or Switch mode,
  or the Linux 5.10 image. Wireless pads need a USB receiver or cable, or to be paired with the Pi beforehand.
- **An app returns straight to the launcher with an error:** the end of its output is on screen and the full
  log is on this drive in `launcher/logs`.
- **"Plug in the apps drive" stays on screen:** this is not the drive you installed from, or it was reformatted.
- **No sound in an app:** the Pi may be using its headphone jack. Choose HDMI once in the desktop's sound settings
  before installing, or with `alsamixer`.
- **Launcher messages:** `journalctl -u pi-launcher` on the Pi.

## What is in `launcher`

`install.sh` is the installer, `bin/pi-launcher` the ready-made ARM64 program, and `src` its source, which
`src/build.sh` rebuilds. It includes stb_image and stb_truetype (public domain) and Noto Sans (SIL Open Font License).
