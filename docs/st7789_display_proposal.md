# ST7789 Display Proposal

## Objective

Add a build option for the ST7789 240x240 SPI display while keeping the existing ILI9225 build working. The ST7789 build should support the requested wiring:

- SCL -> GP18
- SDA -> GP19
- RES -> GP20
- DC -> GP17
- LED -> GP22

The firmware should continue to render the Game Boy frame correctly, centered on the larger panel, and should not regress the current ILI9225 configuration.

## Current Codebase Observations

- The display stack is currently ILI9225-specific end to end. The public header is [inc/mk_ili9225.h](/home/chris/Pico-GB/inc/mk_ili9225.h) and the implementation is [src/mk_ili9225.c](/home/chris/Pico-GB/src/mk_ili9225.c).
- The GPIO wiring is hard-coded in [src/main.c](/home/chris/Pico-GB/src/main.c): `GP17` CS, `GP18` CLK, `GP19` SDA, `GP20` RS/DC, `GP21` RST, `GP22` LED.
- The requested ST7789 wiring reuses `GP17` as DC and leaves chip select outside firmware control, while `GP20` is reset.
- The build currently produces one executable and always compiles [src/mk_ili9225.c](/home/chris/Pico-GB/src/mk_ili9225.c) from [CMakeLists.txt](/home/chris/Pico-GB/CMakeLists.txt).
- The rendering path in [src/main.c](/home/chris/Pico-GB/src/main.c) assumes the current panel geometry and addressing model, not just SPI transport.
- Several layout values are hard-coded around the 176x220 panel, for example:
  - the scanline write offset `line + 16`
  - the initial game area clear at `(31, 16)`
  - the counter/status update at panel line `190`
  - the counter buffer width `176`
- The Game Boy frame itself remains fixed at `160x144` from [inc/peanut_gb.h](/home/chris/Pico-GB/inc/peanut_gb.h), so the main task is panel adaptation rather than emulator changes.
- The ST7789 note does not mention a CS pin. The current ST7789 implementation therefore assumes the module chip-select is tied active and does not drive CS from firmware.
- Hardware validation showed this no-CS module needed SPI mode 2 for successful bring-up.

## Recommended Approach

Use a build-time panel selection with a dedicated ST7789 driver backend, while keeping the current application-side drawing contract as stable as possible.

This is the lowest-risk path because:

- most of the emulator and menu code can remain unchanged
- the existing ILI9225 build stays available as a known-good target
- the ST7789 work is isolated to a predictable set of files
- panel-specific GPIO, initialization, addressing, and offsets stay in one place

I do not recommend a large display subsystem rewrite as the first step. A full generic LCD abstraction is possible later, but it is not necessary to add ST7789 support.

## Proposed Implementation

### 1. Add a build-time panel selection

Add a CMake option that selects the active LCD controller at compile time.

Recommended interface:

- `PICO_GB_LCD=ILI9225` as the default
- `PICO_GB_LCD=ST7789` for the new panel

Implementation details:

- keep the current executable name unless there is a reason to generate two artifacts
- add a compile definition such as `PICO_GB_LCD_ST7789=1` for the new build
- compile the correct panel driver source based on the selected option

This keeps board support explicit and avoids runtime detection complexity.

### 2. Separate panel-specific logic from panel-independent rendering calls

Keep the current high-level call pattern used by [src/main.c](/home/chris/Pico-GB/src/main.c), but make the backend implementation panel-dependent.

For the first pass, the safest option is:

- keep the current function surface used by the application
- provide an ST7789 implementation that satisfies the same practical drawing contract
- avoid renaming the whole LCD API during the first feature addition

That means the application can continue to call functions like:

- init display
- set the current scanline target
- write a line of RGB565 pixels
- fill rectangles
- blit framebuffer regions
- draw text

Internally, the ST7789 backend will translate those operations into `CASET`, `RASET`, `RAMWR`, `MADCTL`, `COLMOD`, and sleep/display control commands.

### 3. Add an ST7789 backend

Create a new source file for the ST7789 panel driver. It should provide:

- hardware reset sequence
- sleep exit and display enable sequence
- RGB565 pixel mode via `COLMOD = 0x55`
- orientation setup via `MADCTL`
- per-window addressing using `CASET` and `RASET`
- pixel streaming using `RAMWR`
- backlight control through the existing LED GPIO helper

Recommended initialization sequence shape:

1. Configure GPIO idle states.
2. Reset the panel.
3. Send `SWRESET` and wait.
4. Send `SLPOUT` and wait.
5. Program `COLMOD` to 16-bit color.
6. Program `MADCTL` for the selected orientation and RGB/BGR order.
7. Program inversion if required by the specific module.
8. Send `DISPON`.
9. Enable the backlight.

The exact register values should be kept in one place because ST7789 modules vary slightly by tab color, offset, and color order.

### 4. Parameterize panel geometry and remove hard-coded ILI9225 placement values

The main code should stop embedding literal panel coordinates that only make sense for the 176x220 layout.

Introduce derived layout constants:

- `PANEL_WIDTH`
- `PANEL_HEIGHT`
- `GB_FRAME_WIDTH = 160`
- `GB_FRAME_HEIGHT = 144`
- `GB_X_OFFSET = (PANEL_WIDTH - GB_FRAME_WIDTH) / 2`
- `GB_Y_OFFSET = (PANEL_HEIGHT - GB_FRAME_HEIGHT) / 2`

For ST7789 `240x240`, that yields:

- `GB_X_OFFSET = 40`
- `GB_Y_OFFSET = 48`

Then update the current display code so these values are derived rather than hard-coded.

Examples of code that should be converted:

- initial clear of the game viewport
- per-line drawing offset
- splash/logo placement
- menu title and footer placement
- status/counter overlay placement and width

This is important even if the ST7789 driver is correct, because several visible UI elements currently assume the old panel margins.

### 5. Preserve the existing scanline renderer contract

The current emulator path renders one Game Boy line at a time from core 1 in [src/main.c](/home/chris/Pico-GB/src/main.c). That is good for performance and should be preserved.

The ST7789 backend should therefore support the same practical flow:

1. select the logical target line
2. stream one 160-pixel RGB565 line

The implementation does not need to behave exactly like the ILI9225 register model internally. It only needs to preserve the behavior expected by the renderer.

For ST7789, that likely means:

- storing the logical line selected by the existing `set_x`-style call
- translating that into a one-line address window during `write_pixels`
- adding the computed `GB_X_OFFSET` and `GB_Y_OFFSET`
- applying the selected rotation in one place

This avoids invasive changes to the emulator core and multicore command path.

### 6. Make panel orientation explicit

The ILI9225 helper code currently mixes logical coordinates with controller-specific rotated addressing. The ST7789 implementation should not repeat that implicitly.

Add an explicit orientation decision in the new backend:

- portrait with rotated framebuffer mapping, or
- landscape mapping that still matches the current logical draw order

Recommendation:

- choose the orientation that lets a Game Boy scanline map cleanly to a single contiguous ST7789 memory write
- keep all rotation logic inside the ST7789 driver
- keep application code using logical `x`, `y`, `width`, `height` values

This is the point that will determine whether the final implementation stays simple or becomes fragile.

### 7. Support panel-specific visible-area offsets

Many ST7789 `240x240` modules use a `240x320` controller memory map with a visible window offset into GRAM. Even modules sold under the same name can differ.

The ST7789 backend should therefore expose panel tuning constants such as:

- `ST7789_X_OFFSET`
- `ST7789_Y_OFFSET`
- `ST7789_MADCTL`
- `ST7789_INVERT_COLORS`
- optional `ST7789_BGR`

These constants should be grouped together so a module-specific adjustment does not require touching the renderer.

### 8. Handle chip select explicitly

Because the request only lists `SCL`, `SDA`, `RES`, `DC`, and `LED`, the current implementation assumes the ST7789 module chip-select is tied active and does not require a firmware CS pin.

If a later hardware revision exposes CS separately, it can be reintroduced as a panel option without affecting the application-side renderer.

### 9. Update documentation and pinout notes

Once implemented, update the hardware/build documentation to show both supported display variants.

At minimum, the docs should state:

- which build option corresponds to ILI9225 and ST7789
- the exact ST7789 pin mapping
- whether CS is required or optional for the tested module
- any known module-specific tuning values such as offsets or inversion

## Files Expected To Change

- [CMakeLists.txt](/home/chris/Pico-GB/CMakeLists.txt)
- [src/main.c](/home/chris/Pico-GB/src/main.c)
- [inc/mk_ili9225.h](/home/chris/Pico-GB/inc/mk_ili9225.h) or a new shared LCD header if you decide to introduce one
- [src/mk_ili9225.c](/home/chris/Pico-GB/src/mk_ili9225.c)
- a new ST7789 driver source file, likely under `src/`
- optionally a new ST7789 header under `inc/`
- [README.md](/home/chris/Pico-GB/README.md)

## Suggested Implementation Order

1. Add the CMake panel-selection option and keep ILI9225 as the default.
2. Introduce panel geometry constants and replace the hard-coded placement values in [src/main.c](/home/chris/Pico-GB/src/main.c).
3. Add the ST7789 backend with configurable offsets, orientation, and inversion.
4. Wire the ST7789 GPIO mapping so `GP20` is reset and `GP21` is DC for that build.
5. Bring up the panel with a simple fill test and verify color order.
6. Verify the Game Boy frame is centered at `(40, 48)` on the ST7789 build.
7. Verify menu, splash, and counter/status overlays still draw in sensible positions.
8. Update README and wiring documentation.

## Validation Checklist

- ILI9225 build still compiles and behaves as before.
- ST7789 build compiles without changing emulator logic.
- ST7789 reset and sleep-exit sequencing are stable across cold boot and reboot.
- Colors are correct in RGB565 mode.
- The Game Boy frame is centered on the 240x240 panel.
- No content is clipped by hidden-row or hidden-column offsets.
- Splash screen and menus remain readable.
- Button counter or status overlays no longer assume a `176`-pixel panel width.
- Backlight control still works on `GP22`.

## Risks And Open Questions

- The exact ST7789 module variant matters. Some boards need display inversion enabled, some need it disabled.
- The visible GRAM offset is not universal across ST7789 `240x240` modules.
- The request does not specify CS wiring. That needs to be confirmed during implementation.
- If the selected orientation is wrong, the scanline path will still build but the image may appear rotated, mirrored, or offset.
- If you later want to support additional LCD types, a generic LCD interface may become worthwhile, but that is a follow-up cleanup, not a prerequisite for ST7789 support.

## Recommendation

Implement ST7789 support as a separate build-time panel backend and, in the same change, replace the geometry hard-codes in [src/main.c](/home/chris/Pico-GB/src/main.c) with derived panel/layout constants.

That gives you a practical path to a working ST7789 firmware build without destabilizing the existing ILI9225 path, and it fixes the real source of most portability issues: panel-specific assumptions that currently live outside the driver.