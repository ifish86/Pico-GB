# Menu Update 1 Proposal

## Objective

Add a two-pane launcher menu that lets the user switch between ROM selection and configuration, with the first configuration item being sound volume. The configuration volume options should be `0%`, `25%`, `50%`, `75%`, and `100%`, with `50%` as the default. The bottom of the screen should display `A to Select` and `B to toggle roms/config`.

## Current Codebase Observations

- The ROM selector lives in `src/main.c` inside `rom_file_selector()` and currently treats either `A` or `B` as "load the selected ROM".
- The selector already has a single highlighted row and simple page navigation with `Up`, `Down`, `Left`, and `Right`.
- Audio output is already software-scaled in `ext/i2s/i2s.c` during `i2s_dma_write()`, so the requested "software driven in the i2s data sent" behavior matches the current architecture.
- The current i2s volume API stores a shift amount, not a percentage. That is enough for rough attenuation, but it cannot represent exact `25%`, `50%`, `75%`, `100%` levels.
- `rom_file_selector()` currently declares `num_page` without initializing it. This should be corrected while touching the menu code.

## Proposed Implementation

### 1. Introduce explicit launcher state

Add small launcher state in `src/main.c` for:

- active pane: `ROMS` or `CONFIG`
- selected ROM row
- selected config row
- current config values
- current ROM page

For this update, the config menu can contain one item:

- `Sound Volume: 0% / 25% / 50% / 75% / 100%`

This avoids overloading the existing single `selected` index and makes later config items straightforward to add.

### 2. Split rendering into ROM list, config list, and footer

Refactor the current selector drawing into three small helpers in `src/main.c`:

- draw ROM page
- draw config pane
- draw footer/help text

Rendering rules:

- Only one pane is active at a time.
- The active pane gets the highlight color.
- The inactive pane remains visible but unhighlighted if there is room, or can be rendered as a compact header if the screen is too tight.
- The footer always shows:

`A to Select`

`B to toggle roms/config`

If vertical space is limited on the 176x220 display, prioritize keeping the full ROM list visible and render the config pane in a compact block near the bottom or as a short section above the footer.

### 3. Change input behavior to match the new menu model

Update `rom_file_selector()` input handling as follows:

- `Up` / `Down`
  - In ROM pane: move ROM selection.
  - In CONFIG pane: move between config rows. For this change there is only one row, so the cursor will stay on volume.
- `Left` / `Right`
  - In ROM pane: keep current page navigation behavior.
  - In CONFIG pane: cycle the selected config value through the five volume levels.
- `A`
  - In ROM pane: load the selected ROM.
  - In CONFIG pane: optionally no-op for volume, or behave the same as `Right` to advance the setting. The simpler behavior is to leave value changes on `Left` / `Right` and use `A` as the generic confirm button.
- `B`
  - Toggle active pane between ROMS and CONFIG.
- `Start`
  - Preserve the current "restart last game" shortcut unless there is a reason to remove it.

This change also removes the current ambiguous `if(!a | !b)` behavior, which incorrectly makes `B` load a ROM.

### 4. Replace shift-based volume steps with percentage-based scaling

Update `ext/i2s/i2s.h` and `ext/i2s/i2s.c` so the menu can express exact user-facing percentages.

Recommended change:

- Store volume as an enum or percent index instead of a raw bit-shift.
- Add a small mapping table for the five supported values.
- In `i2s_dma_write()`, scale each 16-bit sample using integer math before writing to the DMA buffer.

Example mapping:

- `0` -> `0%`
- `1` -> `25%`
- `2` -> `50%`
- `3` -> `75%`
- `4` -> `100%`

Example scaling formula:

`scaled = (sample * percent) / 100`

Implementation notes:

- Use a wider temporary type such as `int32_t` for the multiply to avoid overflow during scaling.
- Keep the scaling inside `i2s_dma_write()` so the APU output format does not need to change.
- Set the default launcher value to `50%`, then apply that to the i2s config before the first ROM starts.

### 5. Set the default volume at startup and keep hotkeys consistent

Current startup code sets `i2s_volume(&i2s_config, 2);`, which is tied to the old shift-based model and does not match a clear `50%` default.

Change this so startup explicitly sets the menu default volume level before `i2s_init()` or immediately after config creation.

Also decide how runtime hotkeys should behave:

- Best short-term option: keep `select + up/down`, but make them step through the same five menu levels.
- Better consistency: reuse the same setter used by the config menu so both control paths always agree.

### 6. Validation and edge cases

Verify these cases during implementation:

- The selector boots with ROM pane active and volume at `50%`.
- `B` only toggles panes and never loads a ROM.
- `A` only performs the action for the active pane.
- ROM page navigation still works.
- Volume changes immediately affect audio for the next launched ROM.
- `0%` is silent and `100%` is full-scale output.
- The footer text fits on screen and remains readable.
- `num_page` starts at `0` and no longer depends on uninitialized stack data.

## Suggested Implementation Order

1. Initialize and clean up the existing selector state in `src/main.c`, including fixing `num_page`.
2. Add the launcher pane state and footer rendering.
3. Change button handling so `B` toggles panes and `A` selects only within the active pane.
4. Add the config pane with the volume row and visible current value.
5. Replace the i2s shift-based volume model with five explicit percentage levels.
6. Reconnect startup defaults and any runtime hotkeys to the new volume setter.
7. Build and validate the menu flow and audio behavior on hardware.

## Files Expected To Change

- `src/main.c`
- `ext/i2s/i2s.h`
- `ext/i2s/i2s.c`

## Notes

This can be implemented as a focused change without touching the emulator core or APU generation. The main work is menu state/rendering in `src/main.c` and making the i2s volume control represent exact user-facing percentages instead of bit-shift attenuation.