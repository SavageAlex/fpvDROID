# fpvDROID on a Meta Quest 3

The same app, built with `-Pquest`. In the headset's home it is a panel, with the menu as on a phone. **View → Enter VR**
shows the picture in front of your eyes and following your head, as in FPV goggles, with your surroundings around it
(**View → Passthrough**) or black.

**Experimental.** It runs on a Quest 3, with a TP-Link Archer T3U Plus; little of it has been tried there so far.

## What you need

- A Quest 3 or 3S in developer mode.
- The adapter the phone app needs (RTL8812BU, see the [readme](../README.md#what-you-need)), and a USB-C OTG adapter or cable.
  The headset's USB-C port is then taken: it runs on its battery, which feeds the adapter too.

## Install

Build it with `nix-shell --run "scripts/build-android.sh release -Pquest"`, or run the **quest** workflow on GitHub (Actions)
and take `fpvdroid-quest3.apk` from its artifacts. Then:

    adb install -r fpvdroid-quest3.apk

It is in the headset's library under Unknown sources. It is signed with another key than the phone's releases, and does not
look for them.

## In VR

| Controller | |
|---|---|
| Stick up / down | Picture larger / smaller (kept) |
| Stick left / right | Surroundings darker / brighter (kept) |
| Stick pressed in, held | Start / stop recording |
| A or X, held | Picture stands still in the room; again: follows the head |
| Trigger, held | Surroundings seen / black (kept) |
| B or Y, held | Back to the panel |

The buttons have to be held for 0.8 s, so that a controller knocked in flight does not take the picture away. The controllers
can be put away: the picture needs none. Choose the channel on the panel first. Auto-record works in VR.

While a clip is recorded, **REC** and its length stand above the picture, and the clip's name once it is saved. With **Record
microphone** on, the headset's microphones are taken without noise reduction, as far as it lets an app have that.

If the adapter drops out, the colour bars come up and the app opens it again by itself. Why it dropped out is said on the
panel only.

## How it works

`VrActivity` is `MainActivity` without its window. `native/xr/xr_screen.cpp` has OpenXR make an Android Surface that the
headset's compositor shows as a flat layer (`XR_KHR_android_surface_swapchain`), and `render/screen.h` draws on that as on a
phone's screen. Between the panel and VR the adapter is closed and opened again, which takes a few seconds.

Front-buffer drawing is off on a Quest: the picture goes through the headset's compositor, so the phone's delay figures do not
hold here.

## To check on a headset

- The panel gets USB permission for the adapter, and the adapter comes up at USB 3.
- Enter VR shows the picture, the right way up; B held comes back to the panel.
- The headset taken off and put on again: the picture comes back.
- The adapter pulled and plugged in while in VR: the picture comes back, and no panel comes up over it.
- HDZero keeps up (the app warns on the panel where it does not).

`adb logcat | grep -E "vr:|screen:"` has what the VR side says.
