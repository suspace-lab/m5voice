# VPet sprite extraction

The source sheet is a Digimon LCD sprite sheet with white page background and
transparent sprite canvases.

Current extraction assumptions:

- first transparent pixel: `(94, 44)`
- sprite frame size: `16x16`
- frame slots are detected from transparent or non-white 16px-wide runs
- a large horizontal gap starts a new Digimon resource group
- each resource group gets a local y adjustment to avoid full-white crop edges
- each Digimon resource group uses the first four frames as:
  - `walk_0`
  - `walk_1`
  - `attack`
  - `tired`
- later monochrome frames are exported as `mono_00.png`, `mono_01.png`, and so on
- extraction stops before the large vertical gap at the bottom glyph/icon area

Run:

```bash
python3 vpet/extract_sprites.py
```

Outputs:

```text
vpet/extracted_all/
  manifest.json
  contact_sheet.png
  digimon_000/
    walk_0.png
    walk_1.png
    attack.png
    tired.png
    mono_00.png
```

`contact_sheet.png` is the quickest visual check before generating firmware
resources.

## Firmware module

The standalone firmware module lives in:

```text
vpet/firmware/
  VPet.h
  VPet.cpp
  VPetDefaultAssets.h
  generate_default_assets.py
```

`VPetDefaultAssets.h` currently embeds all extracted `digimon_*` resources as
RGB565 pixels plus a 1-bit alpha mask for the four color frames.

Regenerate the default asset header after changing the selected sprite:

```bash
python3 vpet/firmware/generate_default_assets.py
```

Expected integration shape:

```cpp
#include "../../vpet/firmware/VPet.h"

vpet::VPet pet;

void setup() {
  pet.begin(millis());
}

void loop() {
  bool deviceMoved = false;  // Fill from IMU/motion logic in main.cpp.
  pet.update(millis(), deviceMoved);
  if (pet.dirty()) {
    pet.draw(M5.Display, 48, 14);
  }
}
```

The current firmware integration uses `firmware/src/vpet_module.cpp` as a thin
PlatformIO bridge so the standalone `vpet/firmware/VPet.cpp` file is compiled
without moving the module into `firmware/src`.

Behavior:

- `walk_0` and `walk_1` loop while active.
- `attack` plays at random intervals.
- `tired` is shown after a long idle period without motion.
- The main menu picks a random pet each time it is entered.
- The menu pet walks left/right inside the centered 80% of screen width.
