# Firmware modules

`main.cpp` still owns the screen flow and WebSocket response handling, but the
low-level interactions are split into small reusable modules.

## HomePetController

`HomePetController` owns the menu pet as a lightweight companion:

- randomly chooses a pet whenever the menu is entered
- keeps the pet walking inside the centered 80% screen width
- reacts to tilt and shake using the IMU
- enters a tired pose after inactivity
- exposes listening/thinking moods for voice and agent lifecycle events
- repaints only the previous/current pet bounds to reduce flicker

It intentionally uses only the four color frames in `VPetDefaultAssets.h`:
walk 0, walk 1, attack, and tired. The black-and-white extracted frames are not
included in firmware yet.

## Notification Messages

The firmware handles server-pushed notification messages:

```json
{"type":"notification","text":"message to show","beep":true}
```

When received, the device wakes the display, switches to a notification screen,
shows the current message, and optionally plays a short beep. Press A or B to
return to the menu. This works while the WebSocket connection is alive; ESP32
deep sleep cannot receive WebSocket pushes.

## VoiceInputModule

`VoiceInputModule` handles Button A hold-to-talk:

- waits for a long press
- sends `audio_start` with the caller-provided scene
- streams PCM chunks over WebSocket
- maintains and draws the waveform
- sends `audio_end` on release

The caller still decides how ASR/agent responses are rendered.

## MotionScroller

`MotionScroller` handles Button B marble-style motion input:

- captures the current device plane when B is first pressed
- enters active mode after the long-press threshold
- projects gravity onto the captured plane to estimate roll direction
- returns accelerated `deltaX` / `deltaY` cursor movement
- reports a short click when B is released before the long-press threshold
- supports axis swap/sign config for portrait display orientation

`main.cpp` uses this both for menu selection and session scrolling. The same
delta output can be reused later for keyboard cursor movement.
