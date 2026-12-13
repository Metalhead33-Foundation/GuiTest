// The virtual canvas the whole interface is laid out on.
//
// `UI` is a `GUI.Layout`: every number in the screens is in canvas units, so the same
// menu appears on a 640x480 window and on a 1920x1080 one. The engine fits the canvas
// into the window (0.8x at 640x480, letterboxed when the window is wider than 4:3), and
// a script never reads the real resolution to do it.
//
// Two ways to write a coordinate, both resolution-free:
//   * canvas units    - `y: 160`, `width: 360`
//   * normalized 0..1 - `UI.x(0.5)`, `UI.w(0.45)`

import * as GUI from 'GUI';

export const UI = new GUI.Layout({ width: 800, height: 600 });
print(`Layout: ${UI.width}x${UI.height} canvas at ${UI.scale.toFixed(2)}x ` +
      `(${UI.resolution.width}x${UI.resolution.height} window)`);

export const BUTTON_WIDTH = 360;
export const BUTTON_HEIGHT = 56;
export const BUTTON_GAP = 14;
export const COLUMN_X = (UI.width - BUTTON_WIDTH) / 2;
export const ROW_PITCH = BUTTON_HEIGHT + BUTTON_GAP;

// The settings screen's right half: the slider starts just past the middle of the
// canvas and the readout keeps a fixed slice of the right edge.
export const MARGIN = UI.w(0.06);                // 48 canvas units
export const SLIDER_X = UI.x(0.51);              // 408
export const READOUT_WIDTH = UI.w(0.09);         // 72
export const READOUT_X = UI.width - MARGIN - READOUT_WIDTH;
export const SLIDER_WIDTH = READOUT_X - SLIDER_X - MARGIN;

// Fader rows are tighter than the menu's button pitch, which leaves the lower half of
// the canvas free for the display settings and the splitter.
export const ROW_HEIGHT = 40;
export const SETTINGS_ROW_PITCH = 56;
export const FIRST_SETTINGS_ROW = 152;
