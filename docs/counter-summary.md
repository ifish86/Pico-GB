# Button Counter Feature - Implementation Summary

## Requirement
Display a counter in the upper left corner that increments with each button press while a ROM is loaded.

## Implementation Steps

### 1. State Management
- Add a global counter variable to track button presses (unsigned int):
  ```c
  static unsigned int button_press_counter = 0;
  ```
- Ensure counter resets when a new ROM is loaded
- Store counter state persistently if needed across ROM changes

### 2. Button Input Handling
- Modify the button press detection logic in `main.c`:
  - Identify existing button input handler
  - Increment counter on each button press event
  - Ensure debouncing is applied to avoid multiple counts per physical press
  - Counter should increment for ANY button press (or specify if only certain buttons)

### 3. Display Rendering
- Integrate counter display into the existing screen rendering pipeline:
  - Located in `src/main.c` and `src/mk_ili9225.c` (ILI9225 display driver)
  - Add counter text rendering to upper left corner coordinates
  - Use existing font rendering functions
  - Recommended display format: Simple number (e.g., "123") or formatted string (e.g., "Presses: 123")

### 4. ROM State Detection
- Condition display on ROM loaded state:
  - Check existing ROM loading status variable
  - Only render counter when ROM is active
  - Clear counter or hide display when no ROM is loaded

### 5. Technical Details
- **Display Position**: Upper left corner (likely coordinates 0-50 pixels from top/left)
- **Font Size**: Match existing UI elements for consistency
- **Update Frequency**: Update counter display on each frame or only when counter changes
- **Color**: Match existing UI color scheme (check current text colors in `mk_ili9225.c`)
- **Counter Limits**: Decide max value (e.g., 999999 for 6-digit display, or allow overflow)

### 6. Files to Modify
1. **src/main.c** - Add counter variable and button press logic
2. **src/mk_ili9225.c** - Add rendering function for counter display
3. **inc/mk_ili9225.h** - Export counter display function if needed
4. **inc/gbcolors.h** - Reference color constants for counter text

## Testing Checklist
- [ ] Counter increments on button press
- [ ] Counter displays in upper left corner
- [ ] Display hides when ROM is not loaded
- [ ] Counter resets properly on new ROM load
- [ ] Debouncing prevents false increments
- [ ] Display formatting is readable and properly positioned
- [ ] Performance impact is negligible
- [ ] Counter behavior consistent across all button types

## Estimated Complexity
**Low-Medium**: Straightforward feature requiring:
- ~30-50 lines of code for counter logic
- ~20-40 lines for display rendering
- Minimal changes to existing code structure
