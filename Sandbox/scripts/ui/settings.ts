// The settings screen: three volume faders, the display mode, the player's name, the
// splitter demo and the way back.
//
// Only the faders write on every change; the resolution is stored for the next launch
// because a window cannot be resized into a new *mode* while it is open, and the hint
// under the controls says so. Fullscreen is the exception that applies immediately.

import * as GUI from 'GUI';
import CONFIG = require('CONFIG');
import System = require('System');
import * as Layout from '../lib/layout';
import * as Localization from '../lib/localization';
import * as Sound from '../audio/sound';
import * as Screens from './screens';

export interface ResolutionOption {
    label: string;
    width: number;
    height: number;
}

export const RESOLUTIONS: ResolutionOption[] = [
    { label: '640 x 480', width: 640, height: 480 },
    { label: '800 x 600', width: 800, height: 600 },
    { label: '1280 x 720', width: 1280, height: 720 },
    { label: '1920 x 1080', width: 1920, height: 1080 }
];

// A field height, not a row height: a themed frame needs room for its border on both
// sides of the caption. 40 is the default `ComboBoxStyle::headerHeight`.
const COMBO_TALL = 40;

let fullscreen = Boolean(CONFIG.Video?.bFullscreen ?? false);
let fullscreenToggle: GUI.CheckBox | null = null;

/** Applies a fullscreen state to the window and keeps the check box in step. */
function setFullscreen(value: boolean): void {
    fullscreen = value;
    if (fullscreenToggle !== null) fullscreenToggle.checked = fullscreen;
    try {
        System.setFullscreen(fullscreen);
    } catch (error) {
        print(`Fullscreen unavailable: ${error}`);
    }
}

export function toggleFullscreen(): void {
    setFullscreen(!fullscreen);
}

/** Builds the Settings hub: Game and Graphics lead to their own pages, Back returns to the menu. */
export function buildMenu(): void {
    const screen = Screens.screens.settings;
    Screens.addLabel(screen, {
        key: 'settings_title',
        role: 'heading',
        align: 'centre',
        x: Layout.COLUMN_X,
        y: 56,
        width: Layout.BUTTON_WIDTH,
        height: 64
    });
    Screens.addLabel(screen, {
        key: 'settings_hint',
        role: 'placeholder',
        align: 'centre',
        x: Layout.COLUMN_X,
        y: 124,
        width: Layout.BUTTON_WIDTH,
        height: 32
    });
    const entries: { key: string; screen: string }[] = [
        { key: 'menu_game', screen: 'settingsGame' },
        { key: 'menu_graphics', screen: 'graphics' },
        { key: 'menu_back', screen: 'menu' }
    ];
    let y = 182;
    for (const entry of entries) {
        Screens.addButton(screen, entry.key,
            { x: Layout.COLUMN_X, y, width: Layout.BUTTON_WIDTH, height: Layout.BUTTON_HEIGHT },
            { enabled: true, onClick: () => Screens.showScreen(entry.screen) });
        y += Layout.ROW_PITCH;
    }
}

export function build(): void {
    const screen = Screens.screens.settingsGame;
    const rows: { label: string; field: Sound.VolumeField; look: 'wedge' | 'gold' | 'plain' }[] = [
        { label: 'settings_volume_master', field: 'master', look: 'wedge' },
        { label: 'settings_volume_music', field: 'music', look: 'gold' },
        { label: 'settings_volume_effects', field: 'effects', look: 'plain' }
    ];

    Screens.addLabel(screen, {
        key: 'settings_title',
        role: 'heading',
        x: Layout.COLUMN_X,
        y: 56,
        width: Layout.BUTTON_WIDTH,
        height: 64
    });
    Screens.addLabel(screen, {
        key: 'settings_hint',
        role: 'placeholder',
        x: Layout.COLUMN_X,
        y: 120,
        width: Layout.BUTTON_WIDTH,
        height: 32
    });

    let rowY = Layout.FIRST_SETTINGS_ROW;
    for (const row of rows) {
        Screens.addLabel(screen, {
            key: row.label,
            role: 'label',
            align: 'right',
            x: Layout.MARGIN,
            y: rowY,
            width: Math.max(Layout.SLIDER_X - Layout.MARGIN - Layout.MARGIN, 120),
            height: Layout.ROW_HEIGHT
        });
        // One control, three recipes: the master fader is the wedge, music keeps the
        // default gold groove, effects the plain one. `look` chooses theme elements, not
        // a different widget - the gem, the pointer mapping and the hover state are the
        // same on all three.
        const slider = new GUI.Slider({
            x: Layout.SLIDER_X,
            y: rowY,
            width: Layout.SLIDER_WIDTH,
            height: Layout.ROW_HEIGHT,
            min: 0,
            max: 1,
            step: 0.01,
            value: Sound.volumes[row.field],
            fill: 'wedge',
            look: row.look
        });
        const readout = Screens.addLabel(screen, {
            text: `${Math.round(Sound.volumes[row.field] * 100)}%`,
            role: 'label',
            align: 'left',
            x: Layout.READOUT_X,
            y: rowY,
            width: Layout.READOUT_WIDTH,
            height: Layout.ROW_HEIGHT
        });
        slider.onChange = function (value: number) {
            Sound.volumes[row.field] = value;
            readout.text = `${Math.round(value * 100)}%`;
            Sound.applyVolumes();
            Sound.persistVolumes();
        };
        screen.widgets.push(slider);
        rowY += Layout.SETTINGS_ROW_PITCH;
    }

    // The display mode. `GUI.ComboBox` needs no `height`: the wrapper asks the widget
    // for its header and row heights and takes the smallest height that shows every
    // choice, because the open list lives *inside* the control's rectangle.
    const videoWidth = CONFIG.Video?.uWidth ?? 640;
    const videoHeight = CONFIG.Video?.uHeight ?? 480;
    const videoIndex = RESOLUTIONS.findIndex(
        entry => entry.width === videoWidth && entry.height === videoHeight);

    Screens.addLabel(screen, {
        key: 'settings_resolution',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: rowY + 3,
        width: Math.max(Layout.SLIDER_X - Layout.MARGIN - Layout.MARGIN, 120),
        height: 30
    });
    try {
        const combo = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: rowY,
            width: Layout.SLIDER_WIDTH,
            items: RESOLUTIONS.map(entry => entry.label),
            selected: videoIndex
        });
        // The mode is read once, when the window is created, so the choice is stored and
        // the hint below says when it takes effect.
        combo.onChange = function (index: number) {
            const choice = RESOLUTIONS[index];
            if (choice === undefined) return;
            try {
                System.setConfig('Video', 'uWidth', choice.width);
                System.setConfig('Video', 'uHeight', choice.height);
            } catch (error) {
                print(`Could not store the resolution: ${error}`);
            }
        };
        screen.widgets.push(combo);
    } catch (error) {
        print(`Resolution picker unavailable: ${error}`);
    }

    // A check box is a `Button` with a glyph, so the caption, the hover state and the
    // press/release rule all come from the button the script already knows.
    try {
        fullscreenToggle = new GUI.CheckBox({
            x: Layout.SLIDER_X,
            y: rowY + COMBO_TALL + 14,
            width: Layout.SLIDER_WIDTH,
            height: 32,
            text: Localization.t('settings_fullscreen'),
            checked: fullscreen
        });
        // Unlike the resolution this applies immediately: the window can go fullscreen
        // without being recreated, and the scene refits its canvas afterwards.
        fullscreenToggle.onChange = function (checked: boolean) {
            setFullscreen(checked);
        };
        screen.widgets.push(fullscreenToggle);
    } catch (error) {
        print(`Fullscreen toggle unavailable: ${error}`);
    }

    // The player's name. `GUI.TextInput` is the editable field the scene paints through
    // the label/text pass and feeds from the window's key and text events; the theme
    // frames it with `frame_text`. `onChange` writes the name into the configuration.
    const nameY = rowY + COMBO_TALL + 56;
    Screens.addLabel(screen, {
        key: 'settings_player_name',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: nameY,
        width: Math.max(Layout.SLIDER_X - Layout.MARGIN - Layout.MARGIN, 120),
        height: 24
    });
    try {
        const field = new GUI.TextInput({
            x: Layout.SLIDER_X,
            y: nameY - 6,
            width: Layout.UI.width - Layout.SLIDER_X - Layout.MARGIN,
            height: 44,
            placeholder: Localization.t('settings_field_hint'),
            text: CONFIG.Game?.sPlayerName ?? ''
        });
        field.onChange = function (value: string) {
            try {
                System.setConfig('Game', 'sPlayerName', value);
            } catch (error) {
                print(`Could not store the player name: ${error}`);
            }
        };
        // The settings screen owns it, so `showScreen()` hides it with the rest.
        screen.widgets.push(field);
    } catch (error) {
        print(`Text field unavailable: ${error}`);
    }
}

// The footer is a second pass on purpose: the menu bar is global chrome, and the
// reference captures were taken with it created before the back button and the
// splitter. Keeping that order keeps the scene's widget list - and therefore a
// headless `state` capture - identical.
export function buildFooter(): void {
    const screen = Screens.screens.settingsGame;
    const nameY = Layout.FIRST_SETTINGS_ROW + 3 * Layout.SETTINGS_ROW_PITCH + COMBO_TALL + 56;


    // The one setting that cannot take effect before the window is recreated says so,
    // right under the controls it applies to.
    Screens.addLabel(screen, {
        key: 'settings_restart',
        role: 'placeholder',
        x: Layout.MARGIN,
        y: nameY + 50,
        width: Layout.UI.width - 2 * Layout.MARGIN,
        height: 20
    });
    Screens.addButton(screen, 'menu_back',
        { x: Layout.COLUMN_X, y: nameY + 78, width: Layout.BUTTON_WIDTH, height: Layout.BUTTON_HEIGHT },
        { enabled: true, onClick: () => Screens.showScreen('settings') });

    // The splitter demo: two labelled panes and a draggable divider, filling the bottom
    // strip the rest of the layout leaves free. `tabStop: false` keeps the focus chain
    // the focus capture pins unchanged; a production splitter would normally be a Tab
    // stop, and the arrows move the divider by eight pixels (Shift: four steps).
    try {
        const splitter = new GUI.Splitter({
            x: Layout.MARGIN, y: 554, width: Layout.UI.width - 2 * Layout.MARGIN, height: 36,
            orientation: 'vertical',
            ratio: 0.5,
            minSize: 120,
            minExtra: 120,
            thickness: 6,
            tabStop: false,
            first: { text: Localization.t('demo_left_pane'), align: 'centre' },
            second: { text: Localization.t('demo_right_pane'), align: 'centre' }
        });
        screen.widgets.push(splitter);
    } catch (error) {
        print(`Splitter unavailable: ${error}`);
    }
}

