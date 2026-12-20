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

## Red vs Blue

A button-mashing race in `apps/red-vs-blue` for up to eight controllers. The team with the most presses of A in ten
seconds wins.

| Button | Action |
|---|---|
| A | Join, then mash it during the round |
| Left / Right | Change team before a round |
| B | Leave, or go back to the teams after a round |
| Start | Play / play again |
| Select | Quit, from the team screen |

A team with no players is played by the computer. If one team has more players, the average per player counts.
If the scores are level, the team that got there first wins.

Sounds are WAV files in `apps/red-vs-blue/sounds`. Replace any of them, keeping the file name, to change it.

## Gomoku

Five in a row, in `apps/gomoku`. Take turns placing stones on a 15 x 15 board. The first to make an unbroken line of
five or more, across, down or diagonally, wins. Play against the computer (Easy, Normal or Hard) or a friend, passing
one controller or using two.

| Button | Action |
|---|---|
| D-pad or left stick | Move. Hold to keep moving |
| A | Place a stone / play again |
| B | Undo. Against the computer, its reply goes back too |
| Start | Menu: new game, main menu, quit |

Black goes first, and the players swap colours after every game. The score is kept until you go back to the main
menu. Sounds are WAV files in `apps/gomoku/sounds`; `apps/gomoku/src` holds the source.

## 2024-11-03

A small 3D Godot game from [itch.io](https://samybencherif.itch.io/2024-11-03), in `apps/2024-11-03`: roll around a
grid room and throw glowing balls.

| Button | Action |
|---|---|
| Left stick or D-pad | Move |
| Right stick | Look |
| A | Jump |
| RT, RB, X or B | Throw a ball |

The game was made for keyboard and mouse. `src/gamepad.gd` turns the controller into those keys and mouse moves, and
the game's own scripts are unchanged. `2024-11-03.arm64` is Godot's official 4.3 runtime for Linux ARM64, and
`2024-11-03.pck` is the itch.io web build repacked by `src/rebuild.sh`, with the floor texture stored uncompressed so
any graphics chip can show it. It needs the desktop image (`display = x11`). Change the look speed at the top of
`src/gamepad.gd`, then run `sh apps/2024-11-03/src/rebuild.sh` on a PC with Python 3.

## Kick the Bucket

A puzzle game from [itch.io](https://samybencherif.itch.io/kick-the-bucket), in `apps/kick-the-bucket`, rewritten
for the gamepad. Kick the bucket from crate to crate, scoop up every toy and drop each one on its own plate.
Touching an angry block starts the level again.

| Button | Action |
|---|---|
| Left stick | Aim |
| D-pad left / right | Turn the aim slowly, for precision |
| L / R | Turn the aim an eighth of a turn |
| A | Kick |
| B | Start the level again |
| Start or Select | Back to the menu. Select on the menu quits |

The original was played with the mouse: you dragged away from the bucket and let go. Here you point the stick where
the bucket should go. How hard you dragged only changed its speed, so every kick now has the same speed. The levels,
pictures and sounds are the original's. A bucket that flies off the screen starts the level again by itself.

Levels you have reached stay unlocked, in `apps/kick-the-bucket/progress.txt`; delete it to start over. The levels
are text files in `apps/kick-the-bucket/levels`, one thing per line (`crate 3 -1`, `saveplate -2 2 ducky`), and a
`level_9.txt` would be added after the eighth. `apps/kick-the-bucket/src` holds the source.

## Walk Around

A spooky first-person 3D game from [itch.io](https://samybencherif.itch.io/walk-around), in `apps/walk-around`.
Walk the narrow paths in the dark, carry each key to the lock of its colour, and find the green key to win. Step off
the edge and you fall back in from the sky, still holding your key.

| Button | Action |
|---|---|
| Left stick or D-pad | Walk |
| Right stick | Look. L and R also turn |
| A | Pick up a key, or swap it for the one you hold |
| Start | Menu: keep playing, start over, quit |

The original was written in C with raylib for keyboard and mouse. Here its game code is kept and drawn by a small
software renderer, like Draw and Red vs Blue, so it needs no graphics driver (`display = kms`). The level, models and
texture are the original's, built into the program. The differences: you start looking ahead rather than at the sky,
looking up or down no longer slows your walking, and you can no longer fall through the seam between two floor tiles.
`apps/walk-around/src` holds the source, with the original as `original-raylib.c`.

## TEN

Ultimate tic-tac-toe for two players, in `apps/ten`, ported from the TIC-80 version of TEN by Samy Bencherif
(a rewrite of tengame.info). Each big square holds a small game; where you play inside it decides which big square
your opponent plays in next. Win three big squares in a row to win.

| Button | Action |
|---|---|
| D-pad or stick | Move |
| A | Choose a square, then place a piece in it |
| Start | Pause: resume, new game, main menu |
| B | Back, from the menus |

Choose One Controller to pass a single pad between you, or Two Controllers for one each. With two, player 2's
controller joins when it is first pressed. The graphics and palette are read from the original cartridge, `ten.tic`,
in the same folder.

## Try it on a PC


On the PC this was made on, plug in your controllers, then run this from the drive's folder (no sudo):

    bash launcher/test-vm/run.sh

A window opens with the launcher running in a virtual machine. Add `--fullscreen` for full screen, `--list` to see
controllers, or `--controller /dev/input/eventN` to pick one (repeat it for more).
Otherwise every connected controller is used. Controllers work only in the window until it closes.
To finish, close the window or choose Start > Shut down.

It uses copies, so drawings made there are not kept. It is a PC, not a Pi: the launcher, Draw, Red vs Blue, Kick the Bucket, Gomoku and script apps run, but
other ARM64 apps show "built for a different processor". Speed, the TV's sound and the Pi's drivers can only be checked on the Pi.

## If something goes wrong

- **"Connect a gamepad" stays on screen:** the system has no driver for the pad. Try its D-input, PC or Switch mode,
  or the Linux 5.10 image. Wireless pads need a USB receiver or cable, or to be paired with the Pi beforehand.
- **An app returns straight to the launcher with an error:** the end of its output is on screen and the full
  log is on this drive in `launcher/logs`.
- **"Plug in the apps drive" stays on screen:** this is not the drive you installed from, or it was reformatted.
- **No sound in Red vs Blue:** it plays to every output at once, so check the TV's volume and the messages in
  `launcher/logs/red-vs-blue.log`.
- **No sound in another app:** the Pi may be using its headphone jack. Choose HDMI once in the desktop's sound settings
  before installing, or with `alsamixer`.
- **Launcher messages:** `journalctl -u pi-launcher` on the Pi.

## What is in `launcher`

`install.sh` is the installer, `bin/pi-launcher` the ready-made ARM64 program, and `src` its source, which
`src/build.sh` rebuilds. It includes stb_image and stb_truetype (public domain) and Noto Sans (SIL Open Font License).
