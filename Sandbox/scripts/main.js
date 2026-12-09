// Sandbox menu.
//
// Everything the player sees is declared here: the screens, their captions, the
// volume sliders and what each entry does. The engine half (GameSystem, GuiScene and
// the Lotte/Haruka/Euphemy libraries) only provides the services these modules expose:
// `System`, `GUI`, `Audio`, `IO` and `Localization`.
//
// Two rules keep this file free of things that belong in C++:
//
// * No visible string is written literally. Every caption is a localization key read
//   from `require('Localization')`; a key the table does not have falls back to the
//   key itself, which is visible but never empty.
// * No layout constant pretends to be a theme. Captions take their font, size and
//   colour from the theme through `element: 'button'` / `role: 'heading'`, so a new
//   theme restyles the menu without touching this script.

const CONFIG = require('CONFIG');
const System = require('System');
const GUI = require('GUI');
const Audio = require('Audio');
const L = require('Localization');

// The 3D scene "New Game" opens (see `SceneView`).
// Also, it might be time to split this into separate modules?

print(`Localization: ${L.count} key(s) loaded`);

/** Caption for a key: the translation when it exists, the key itself otherwise. */
function t(key) {
    return L[key] !== undefined ? L[key] : L.get(key);
}

/** A menu caption whose first letter is the mnemonic (`&Game`). */
function mnemonic(key) {
    return `&${t(key)}`;
}

// 1. The click sound. A missing file is not an error - `valid` is simply false and
//    `play()` does nothing, which is exactly "play it if it exists".
let clickSound = null;
try {
    const sound = new Audio.Sound('/Cursor1.wav');
    if (sound.valid) {
        clickSound = sound;
        print(`Click sound: ${sound.duration.toFixed(3)} s`);
    } else {
        print('No click sound; enabled widgets stay silent');
    }
} catch (error) {
    print(`Click sound unavailable: ${error}`);
}

// 2. Volume state. The values start from the configuration and are written back the
//    moment they change, so the ini file the application saves at exit always matches
//    what the player hears.
const volumes = {
    master: CONFIG.Audio?.fVolumeMaster ?? 1,
    music: CONFIG.Audio?.fVolumeMusic ?? CONFIG.Game?.fModVolume ?? 0.1,
    effects: CONFIG.Audio?.fVolumeEffects ?? 1
};

print(`Volumes from the configuration: master ${Math.round(volumes.master * 100)}%, music ${Math.round(volumes.music * 100)}%, effects ${Math.round(volumes.effects * 100)}%`);

const songPath = CONFIG.Game?.sSongPath ?? '/music/Magnus.it';
let music = null;
try {
    music = new Audio.Module(songPath, {
        volume: volumes.music * volumes.master,
        repeating: true,
        playing: true
    });
} catch (error) {
    print(`Could not start '${songPath}': ${error}`);
}

/** Pushes the volume state into the transport and the one-shot player. */
function applyVolumes() {
    if (music !== null) music.volume = volumes.music * volumes.master;
    if (clickSound !== null) clickSound.volume = volumes.effects * volumes.master;
}

/** Stores the volume state in the configuration the application saves on exit. */
function persistVolumes() {
    try {
        System.setConfig('Audio', 'fVolumeMaster', volumes.master);
        System.setConfig('Audio', 'fVolumeMusic', volumes.music);
        System.setConfig('Audio', 'fVolumeEffects', volumes.effects);
    } catch (error) {
        print(`Could not store the volumes: ${error}`);
    }
}

applyVolumes();

// 3. A disabled entry never reaches its handler, so playing the click here is the
//    same as "only enabled widgets click".
function playClick() {
    if (clickSound !== null) clickSound.play();
}

// 4. Screens. A screen is the set of widgets and captions that are shown or hidden
//    together. Nothing is destroyed when switching, so going back is instant and the
//    sliders keep their state.
const screens = {
    menu: { widgets: [], labels: [] },
    settings: { widgets: [], labels: [] }
};

function addButton(screen, captionKey, rect, options = {}) {
    const enabled = options.enabled ?? true;
    const button = new GUI.Button({
        x: rect.x, y: rect.y, width: rect.width, height: rect.height, enabled,
        tooltip: options.tooltip,
        tooltipTitle: options.tooltipTitle,
        tooltipIcon: options.tooltipIcon,
        showTooltipAlways: options.showTooltipAlways
    });
    // A disabled entry cannot be clicked, so its caption has to look the part. The
    // theme already carries a muted style for that job, which is why the *role*
    // changes instead of a colour being hard-coded here.
    const caption = new GUI.Label({
        key: captionKey,
        role: enabled ? 'label' : 'placeholder',
        x: rect.x,
        y: rect.y,
        width: rect.width,
        height: rect.height
    });
    button.onClick = function () {
        playClick();
        if (options.onClick) options.onClick();
    };
    screen.widgets.push(button);
    screen.labels.push(caption);
    return button;
}

function addLabel(screen, options) {
    const label = new GUI.Label(options);
    screen.labels.push(label);
    return label;
}

/** Shows one screen and hides the other. */
function showScreen(name) {
    for (const [key, screen] of Object.entries(screens)) {
        const visible = key === name;
        for (const widget of screen.widgets) widget.hidden = !visible;
        for (const label of screen.labels) label.hidden = !visible;
    }
}

// 5. The layout. `UI` is a *virtual canvas*: every number below is in canvas units, so
//    the same menu appears on a 640x480 window and on a 1920x1080 one. The engine fits
//    the canvas into the window (0.8x at 640x480, letterboxed when the window is wider
//    than 4:3), and the script never reads the real resolution to do it.
//
//    Two ways to write a coordinate, both resolution-free:
//      * canvas units      - `y: 160`, `width: 360`
//      * normalized 0..1   - `UI.x(0.5)`, `UI.w(0.45)`
const UI = new GUI.Layout({ width: 800, height: 600 });
print(`Layout: ${UI.width}x${UI.height} canvas at ${UI.scale.toFixed(2)}x ` +
      `(${UI.resolution.width}x${UI.resolution.height} window)`);

const BUTTON_WIDTH = 360;
const BUTTON_HEIGHT = 56;
const BUTTON_GAP = 14;
const COLUMN_X = (UI.width - BUTTON_WIDTH) / 2;
const ROW_PITCH = BUTTON_HEIGHT + BUTTON_GAP;

addLabel(screens.menu, {
    key: 'menu_title',
    role: 'heading',
    align: 'centre',
    x: COLUMN_X,
    y: 56,
    width: BUTTON_WIDTH,
    height: 64
});

const entries = [
    // The demonstration view: the level, its camera and the loading screen are the
    // application's; the menu only asks for them and gets out of the way.
    { key: 'menu_new_game', enabled: true,
        onClick: () => System.newGame() },
    { key: 'menu_load_game', enabled: false },
    { key: 'menu_settings', enabled: true, tooltip: t('menu_settings_tooltip'),
        tooltipTitle: t('menu_settings_title'), tooltipIcon: 'info', showTooltipAlways: true,
        onClick: () => showScreen('settings') },
    { key: 'menu_credits', enabled: false },
    { key: 'menu_exit', enabled: true, onClick: () => System.quit() }
];

let nextY = 160;
for (const entry of entries) {
    addButton(screens.menu, entry.key,
        { x: COLUMN_X, y: nextY, width: BUTTON_WIDTH, height: BUTTON_HEIGHT },
        { enabled: entry.enabled, tooltip: entry.tooltip, tooltipTitle: entry.tooltipTitle,
            tooltipIcon: entry.tooltipIcon, showTooltipAlways: entry.showTooltipAlways,
            onClick: entry.onClick });
    nextY += ROW_PITCH;
}

// 6. The settings screen: three volume faders, the display mode and the player's name.
//    "Only volumes" it said, and for a while that was true - a resolution picker and a name
//    field needed a combo box and a check box. Both exist now, so the screen grew.
addLabel(screens.settings, {
    key: 'settings_title',
    role: 'heading',
    x: COLUMN_X,
    y: 56,
    width: BUTTON_WIDTH,
    height: 64
});
addLabel(screens.settings, {
    key: 'settings_hint',
    role: 'placeholder',
    x: COLUMN_X,
    y: 120,
    width: BUTTON_WIDTH,
    height: 32
});

// The right half is written with normalized helpers: the slider starts just past the
// middle of the canvas and the readout keeps a fixed slice of the right edge.
const MARGIN = UI.w(0.06);                       // 48 canvas units
const SLIDER_X = UI.x(0.51);                     // 408
const READOUT_WIDTH = UI.w(0.09);                // 72
const READOUT_X = UI.width - MARGIN - READOUT_WIDTH;
const SLIDER_WIDTH = READOUT_X - SLIDER_X - MARGIN;

// The settings rows are tighter than the menu's button pitch: a fader row is ROW_HEIGHT tall on
// a SETTINGS_ROW_PITCH pitch, which leaves the lower half of the canvas for the display settings.
const ROW_HEIGHT = 40;
const SETTINGS_ROW_PITCH = 56;

const settingsRows = [
    { label: 'settings_volume_master', field: 'master', look: 'wedge' },
    { label: 'settings_volume_music', field: 'music', look: 'gold' },
    { label: 'settings_volume_effects', field: 'effects', look: 'plain' }
];

let rowY = 152;
for (const row of settingsRows) {
    addLabel(screens.settings, {
        key: row.label,
        role: 'label',
        align: 'right',
        x: MARGIN,
        y: rowY,
        width: Math.max(SLIDER_X - MARGIN - MARGIN, 120),
        height: ROW_HEIGHT
    });
    // One control, three recipes: the master fader is the wedge, music keeps the default gold
    // groove, effects the plain one. `look` chooses theme elements, not a different widget - and
    // the gem, the pointer mapping and the hover state are the same on all three, because a
    // smaller handle on one row reads as a different control rather than as a different skin.
    const slider = new GUI.Slider({
        x: SLIDER_X,
        y: rowY,
        width: SLIDER_WIDTH,
        height: ROW_HEIGHT,
        min: 0,
        max: 1,
        step: 0.01,
        value: volumes[row.field],
        look: row.look
    });
    const readout = addLabel(screens.settings, {
        text: `${Math.round(volumes[row.field] * 100)}%`,
        role: 'label',
        align: 'left',
        x: READOUT_X,
        y: rowY,
        width: READOUT_WIDTH,
        height: ROW_HEIGHT
    });
    slider.onChange = function (value) {
        volumes[row.field] = value;
        readout.text = `${Math.round(value * 100)}%`;
        applyVolumes();
        persistVolumes();
    };
    screens.settings.widgets.push(slider);
    rowY += SETTINGS_ROW_PITCH;
}

// 6b. The display mode. `GUI.ComboBox` needs no `height`: the wrapper asks the widget for its
//     header and row heights and takes the smallest height that shows every choice, because the
//     open list lives *inside* the control's rectangle rather than in a popup window.
const RESOLUTIONS = [
    { label: '640 x 480', width: 640, height: 480 },
    { label: '800 x 600', width: 800, height: 600 },
    { label: '1280 x 720', width: 1280, height: 720 },
    { label: '1920 x 1080', width: 1920, height: 1080 }
];
const videoWidth = CONFIG.Video?.uWidth ?? 640;
const videoHeight = CONFIG.Video?.uHeight ?? 480;
const videoIndex = RESOLUTIONS.findIndex(
    entry => entry.width === videoWidth && entry.height === videoHeight);

addLabel(screens.settings, {
    key: 'settings_resolution',
    role: 'label',
    align: 'right',
    x: MARGIN,
    y: rowY + 3,
    width: Math.max(SLIDER_X - MARGIN - MARGIN, 120),
    height: 30
});
try {
    const combo = new GUI.ComboBox({
        x: SLIDER_X,
        y: rowY,
        width: SLIDER_WIDTH,
        items: RESOLUTIONS.map(entry => entry.label),
        selected: videoIndex
    });
    // A window cannot be resized into a new *mode* while it is open, so the choice is stored and
    // the hint below says when it takes effect. That is honest, and it is what the reference
    // engine does too - `uWidth`/`uHeight` are read once, when the window is created.
    combo.onChange = function (index) {
        const choice = RESOLUTIONS[index];
        if (choice === undefined) return;
        try {
            System.setConfig('Video', 'uWidth', choice.width);
            System.setConfig('Video', 'uHeight', choice.height);
        } catch (error) {
            print(`Could not store the resolution: ${error}`);
        }
    };
    screens.settings.widgets.push(combo);
} catch (error) {
    print(`Resolution picker unavailable: ${error}`);
}
// The drop-down is a popup, so this is only the header band. The list sizes itself from the item
// count and hangs outside the control, which is why nothing below it has to be reserved. 40 is the
// default `ComboBoxStyle::headerHeight`, and it is a *field* height: a themed frame needs room for
// its border on both sides of the caption, or the border has nowhere to go.
const COMBO_TALL = 40;

// 6c. A check box is a `Button` with a glyph, so the caption, the hover state and the
//     press/release rule all come from the button the script already knows.
let fullscreen = Boolean(CONFIG.Video?.bFullscreen ?? false);
let fullscreenToggle = null;
try {
    fullscreenToggle = new GUI.CheckBox({
        x: SLIDER_X,
        y: rowY + COMBO_TALL + 14,
        width: SLIDER_WIDTH,
        height: 32,
        text: t('settings_fullscreen'),
        checked: fullscreen
    });
    // Unlike the resolution this applies immediately: the window can go fullscreen without being
    // recreated, and the scene refits its canvas to whatever size the window reports afterwards.
    fullscreenToggle.onChange = function (checked) {
        fullscreen = checked;
        try {
            System.setFullscreen(checked);
        } catch (error) {
            print(`Fullscreen unavailable: ${error}`);
        }
    };
    screens.settings.widgets.push(fullscreenToggle);
} catch (error) {
    print(`Fullscreen toggle unavailable: ${error}`);
}

// 6d. The player's name. `GUI.TextInput` is the editable field the scene paints through the
//     label/text pass and feeds from the window's key and text events; the theme frames it with
//     `frame_text`. `onChange` writes the name into the configuration the application saves.
const NAME_Y = rowY + COMBO_TALL + 56;
addLabel(screens.settings, {
    key: 'settings_player_name',
    role: 'label',
    align: 'right',
    x: MARGIN,
    y: NAME_Y,
    width: Math.max(SLIDER_X - MARGIN - MARGIN, 120),
    height: 24
});
try {
    const field = new GUI.TextInput({
        x: SLIDER_X,
        y: NAME_Y - 6,
        width: UI.width - SLIDER_X - MARGIN,
        height: 44,
        placeholder: t('settings_field_hint'),
        text: CONFIG.Game?.sPlayerName ?? ''
    });
    field.onChange = function (value) {
        try {
            System.setConfig('Game', 'sPlayerName', value);
        } catch (error) {
            print(`Could not store the player name: ${error}`);
        }
    };
    // The settings screen owns it, so `showScreen()` hides it with the rest of the screen.
    screens.settings.widgets.push(field);
} catch (error) {
    print(`Text field unavailable: ${error}`);
}

// 6e. A menu bar is global chrome: it is not part of either screen, so switching screens leaves it
//     in place. Its menus are *data* - the wrapper turns each `items` array into a `Menu`, and an
//     item with an `items` array is a submenu that opens on the pop-up host's stack. `onCommand`
//     receives the identifier each row was authored with, never a row index.
try {
    const menuBar = new GUI.MenuBar({
        x: 0, y: 0, width: UI.width, height: 30,
        // Menu geometry is in window pixels; a fixed title width keeps the headless steps stable
        // whatever the localized title length happens to be.
        titleWidth: 120,
        menus: [
            {
                title: mnemonic('menu_game'),
                items: [
                    { text: mnemonic('menu_settings'), command: 'settings' },
                    { text: mnemonic('menu_main_menu'), command: 'menu' },
                    { separator: true },
                    { text: mnemonic('menu_exit'), command: 'quit' }
                ]
            },
            {
                title: mnemonic('menu_view'),
                items: [
                    { text: mnemonic('menu_toggle_fullscreen'), command: 'fullscreen' },
                    { separator: true },
                    {
                        text: mnemonic('menu_resolution_list'),
                        items: RESOLUTIONS.map(entry => ({
                            text: entry.label,
                            command: `resolution:${entry.width}x${entry.height}`
                        }))
                    }
                ]
            },
            {
                title: mnemonic('menu_help'),
                items: [
                    {
                        text: mnemonic('menu_about'),
                        items: [
                            { text: t('credits_engine'), command: 'about:engine' },
                            { text: t('credits_fonts'), command: 'about:fonts' },
                            { text: t('credits_sounds'), command: 'about:sounds' }
                        ]
                    }
                ]
            }
        ]
    });
    menuBar.onCommand = function (command) {
        playClick();
        if (command === 'settings') {
            showScreen('settings');
        } else if (command === 'menu') {
            showScreen('menu');
        } else if (command === 'quit') {
            System.quit();
        } else if (command === 'fullscreen') {
            fullscreen = !fullscreen;
            if (fullscreenToggle !== null) fullscreenToggle.checked = fullscreen;
            try {
                System.setFullscreen(fullscreen);
            } catch (error) {
                print(`Fullscreen unavailable: ${error}`);
            }
        } else if (command.startsWith('resolution:')) {
            const [width, height] = command.slice('resolution:'.length).split('x').map(Number);
            try {
                System.setConfig('Video', 'uWidth', width);
                System.setConfig('Video', 'uHeight', height);
            } catch (error) {
                print(`Could not store the resolution: ${error}`);
            }
        } else {
            print(`Menu: ${command}`);
        }
    };
} catch (error) {
    print(`Menu bar unavailable: ${error}`);
}

// The one setting that cannot take effect before the window is recreated says so, right under the
// controls it applies to.
addLabel(screens.settings, {
    key: 'settings_restart',
    role: 'placeholder',
    x: MARGIN,
    y: NAME_Y + 50,
    width: UI.width - 2 * MARGIN,
    height: 20
});
addButton(screens.settings, 'menu_back',
    { x: COLUMN_X, y: NAME_Y + 78, width: BUTTON_WIDTH, height: BUTTON_HEIGHT },
    { enabled: true, onClick: () => showScreen('menu') });

// 6f. The splitter demo: two labelled panes and a draggable divider, filling the bottom strip the
//     rest of the settings layout leaves free. `tabStop: false` keeps the focus chain the focus
//     capture pins unchanged; a production splitter would normally be a Tab stop, and the arrows
//     move the divider by eight pixels (Shift: four steps). Dragging is the real gesture: a press
//     on the divider, motion, release - which is what the headless `drag` step exists for.
try {
    const splitter = new GUI.Splitter({
        x: MARGIN, y: 554, width: UI.width - 2 * MARGIN, height: 36,
        orientation: 'vertical',
        ratio: 0.5,
        minSize: 120,
        minExtra: 120,
        thickness: 6,
        tabStop: false,
        first: { text: t('demo_left_pane'), align: 'centre' },
        second: { text: t('demo_right_pane'), align: 'centre' }
    });
    screens.settings.widgets.push(splitter);
} catch (error) {
    print(`Splitter unavailable: ${error}`);
}

// 7. Start on the menu; the settings screen exists but is hidden.
showScreen('menu');
print(`Menu ready: ${screens.menu.widgets.length + screens.settings.widgets.length} widget(s)`);
