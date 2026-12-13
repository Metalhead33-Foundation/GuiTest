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

const GUI = require('GUI');

const UI = new GUI.Layout({ width: 800, height: 600 });
print(`Layout: ${UI.width}x${UI.height} canvas at ${UI.scale.toFixed(2)}x ` +
      `(${UI.resolution.width}x${UI.resolution.height} window)`);

const BUTTON_WIDTH = 360;
const BUTTON_HEIGHT = 56;
const BUTTON_GAP = 14;
const COLUMN_X = (UI.width - BUTTON_WIDTH) / 2;
const ROW_PITCH = BUTTON_HEIGHT + BUTTON_GAP;

// The settings screen's right half: the slider starts just past the middle of the
// canvas and the readout keeps a fixed slice of the right edge.
const MARGIN = UI.w(0.06);                       // 48 canvas units
const SLIDER_X = UI.x(0.51);                     // 408
const READOUT_WIDTH = UI.w(0.09);                // 72
const READOUT_X = UI.width - MARGIN - READOUT_WIDTH;
const SLIDER_WIDTH = READOUT_X - SLIDER_X - MARGIN;

// Fader rows are tighter than the menu's button pitch, which leaves the lower half of
// the canvas free for the display settings and the splitter.
const ROW_HEIGHT = 40;
const SETTINGS_ROW_PITCH = 56;
const FIRST_SETTINGS_ROW = 152;

exports.UI = UI;
exports.BUTTON_WIDTH = BUTTON_WIDTH;
exports.BUTTON_HEIGHT = BUTTON_HEIGHT;
exports.BUTTON_GAP = BUTTON_GAP;
exports.COLUMN_X = COLUMN_X;
exports.ROW_PITCH = ROW_PITCH;
exports.MARGIN = MARGIN;
exports.SLIDER_X = SLIDER_X;
exports.READOUT_WIDTH = READOUT_WIDTH;
exports.READOUT_X = READOUT_X;
exports.SLIDER_WIDTH = SLIDER_WIDTH;
exports.ROW_HEIGHT = ROW_HEIGHT;
exports.SETTINGS_ROW_PITCH = SETTINGS_ROW_PITCH;
exports.FIRST_SETTINGS_ROW = FIRST_SETTINGS_ROW;
