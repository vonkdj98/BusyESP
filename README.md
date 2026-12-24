# BusyESP

A USB desk light that shows your Outlook meetings, so people can see from across the room whether you're free.

It was built to be boring from a security point of view: **no Wi-Fi, no Bluetooth, no cloud, no accounts, and it never sees what your meetings are about.**

| Color | Means |
| --- | --- |
| Green | Nothing in the next hour |
| Blue | A meeting within 60 minutes |
| Yellow | A meeting within 15 minutes (it flashes for 5 seconds at the 1-minute mark) |
| Red | In a meeting, with the minutes left |
| Purple | Do Not Disturb for 30 minutes |

**The button (BOOT):** a short press turns Do Not Disturb on or off. Holding it for 3 seconds turns the screen a quarter turn.

## What you need

- Windows with **classic Outlook**. The new Outlook and Outlook for Mac don't have the interface this uses.
- A light: the [Waveshare ESP32-C6-LCD-1.47](https://www.waveshare.com/wiki/ESP32-C6-LCD-1.47) with this firmware on it.
- A USB-C **data** cable. Charge-only cables light it up, but it will say NO DATA.

## Set it up (your light already has the firmware)

1. Click **Code > Download ZIP** at the top of this page and unzip it.
2. Open the `companion` folder and double-click **Set up BusyESP.cmd**. Windows may ask if you're sure, because it came from the internet.
3. Plug in the light and open Outlook.

It starts by itself every time you sign in, with no window: just a small dot by the clock in the same color as the light (grey means the light isn't plugged in or Outlook isn't open). Point at it to see the status, right-click it to quit. You don't need admin rights. To undo everything, double-click **Remove BusyESP.cmd**.

On a work PC, ask your IT or security team first.

## For whoever has to approve this

**On the PC** (`companion/`, two short PowerShell scripts, nothing compiled)

- `setup.ps1` copies one file to `%LOCALAPPDATA%\BusyESP` and puts one shortcut in the user's Startup folder. No admin rights, service, scheduled task or registry change.
- `busyesp.ps1` asks the Outlook that's already open for each appointment's start, end, busy status and all-day flag. It never reads the subject, location, body, organizer or attendees.
- Every 30 seconds it sends one short line to the light over USB serial, such as `FREE`, `NEXT 12` or `BUSY 25`. That's all the light ever learns.
- Neither script makes any network connection.
- The double-click file runs `setup.ps1` with `-ExecutionPolicy Bypass`, because downloaded scripts are blocked by default. The installed copy runs with `RemoteSigned`. If Group Policy requires signed scripts or blocks them, setup stops and says so.
- A script that starts at sign-in can look suspicious to endpoint protection, and it should. Expect to review it and allow it on purpose.

**On the light** (`firmware/`)

- The chip's USB is a fixed serial and debug port. It can't act as a keyboard or a drive, whatever firmware is on it.
- Wi-Fi, Bluetooth and 802.15.4 aren't built into the firmware.
- It understands six commands: `PING`, `FREE`, `NEXT <min>`, `BUSY <min>`, `DIM` and `DEMO`. Anything else gets `ERR` and changes nothing.
- A light built with the secure profile and locked runs only firmware signed with its maker's key (Secure Boot v2, RSA-3072). JTAG is off for good, and its firmware can't be read back over USB.
- Flash encryption is off on purpose. The firmware is public and the light stores no secrets.

**What it doesn't protect against:** someone with a lab, physical access and a lot of time. Also, any program running as you can send the light a wrong color.

## Build your own

You need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/get-started/) (built and tested with v6.1.1) and an 8 MB board.

```
cd firmware
idf.py -B build-open -D SDKCONFIG=build-open/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build-open -p COM3 flash
python ../tools/send.py COM3 DEMO
```

That's an ordinary, unlocked light. It's all most people need.

**Your own look:** a theme can change the words, pictures and animations, but not the status colors. Copy `firmware/main/theme_default.c` to `personal/sam.c`, remove its `#ifndef` lines, and build with `-D PERSON=sam`. `firmware/main/light.h` lists what a theme can do. The `personal` folder is ignored by git.

### Locking a light

> **This is permanent.** The first start burns fuses inside the chip that can never be undone. If you lose your key, nobody can ever update that light again. Try it on one spare board first.

Read the notes in `firmware/sdkconfig.secure`, make your own signing key, keep it outside this folder and back it up. Every maker uses their own key, and there are none in this project.

`tools/load_light.py` does it in three careful steps: `check` only looks, `trial` loads an unlocked version to test the board, and `lock` loads the signed one. It expects a bootloader signed with a main key and a spare key, saved as `build-secure/bootloader/bootloader-2key.bin`.

Never burn the `DIS_USB_SERIAL_JTAG` fuse. It turns off the USB port the light listens on.

## Credits

The lettering is made from [Inter](https://github.com/rsms/inter), under the SIL Open Font License 1.1. See `firmware/main/INTER-LICENSE.txt`.

Microsoft, Outlook and Windows are trademarks of Microsoft. This project isn't connected to Microsoft, Espressif or Waveshare.
