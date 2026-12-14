// The main menu: the title, the scene selector and six entries.
//
// "New Game" starts the scene chosen in the combo box; "Continue Game" stays disabled
// until a scene has been started, then resumes the paused scene after Esc. Graphics
// lives under Settings (which is its own hub page), so the main menu stays short.

import * as GUI from 'GUI';
import CONFIG = require('CONFIG');
import System = require('System');
import * as Layout from '../lib/layout';
import * as Localization from '../lib/localization';
import * as Screens from './screens';

interface MenuEntry {
    key: string;
    enabled: boolean;
    onClick?: () => void;
}

const MENU_BUTTON_HEIGHT = 48;
const MENU_BUTTON_PITCH = 56;
const MENU_FIRST_BUTTON_Y = 178;

let selectedScene = CONFIG.Game?.sScene ?? 'Sponza Demo';
let continueButton: Screens.ScreenButton | null = null;

function chooseScene(index: number): void {
    const scenes = System.scenes();
    const name = scenes[index];
    if (typeof name !== 'string') return;
    selectedScene = name;
    try {
        System.setConfig('Game', 'sScene', selectedScene);
    } catch (error) {
        print(`Could not store the selected scene: ${error}`);
    }
}

export function build(): void {
    const screen = Screens.screens.menu;
    Screens.addLabel(screen, {
        key: 'menu_title',
        role: 'heading',
        align: 'centre',
        x: Layout.COLUMN_X,
        y: 28,
        width: Layout.BUTTON_WIDTH,
        height: 56
    });
    Screens.addLabel(screen, {
        key: 'menu_scene',
        role: 'label',
        align: 'left',
        x: Layout.COLUMN_X + 6,
        y: 96,
        width: Layout.BUTTON_WIDTH,
        height: 24
    });
    const scenes = System.scenes();
    let selected = scenes.indexOf(selectedScene);
    if (selected < 0) {
        selected = 0;
        selectedScene = scenes[0] ?? 'Sponza Demo';
    }
    try {
        const sceneCombo = new GUI.ComboBox({
            x: Layout.COLUMN_X,
            y: 120,
            width: Layout.BUTTON_WIDTH,
            items: scenes,
            selected
        });
        sceneCombo.onChange = chooseScene;
        screen.widgets.push(sceneCombo);
    } catch (error) {
        print(`Scene picker unavailable: ${error}`);
    }

    const entries: MenuEntry[] = [
        { key: 'menu_new_game', enabled: true, onClick: () => {
            const started = System.newGame(selectedScene);
            if (started && continueButton !== null) {
                continueButton.setEnabled(true);
            }
        } },
        { key: 'menu_continue_game', enabled: false, onClick: () => {
            if (!System.continueGame() && continueButton !== null) {
                continueButton.setEnabled(false);
            }
        } },
        { key: 'menu_load_game', enabled: false },
        { key: 'menu_settings', enabled: true,
            onClick: () => Screens.showScreen('settings') },
        { key: 'menu_credits', enabled: false },
        { key: 'menu_exit', enabled: true, onClick: () => System.quit() }
    ];

    let nextY = MENU_FIRST_BUTTON_Y;
    for (const entry of entries) {
        const tooltip = entry.key === 'menu_settings'
            ? Localization.t('menu_settings_tooltip') : undefined;
        const tooltipTitle = entry.key === 'menu_settings'
            ? Localization.t('menu_settings_title') : undefined;
        const handle = Screens.addButton(screen, entry.key,
            { x: Layout.COLUMN_X, y: nextY, width: Layout.BUTTON_WIDTH,
              height: MENU_BUTTON_HEIGHT },
            { enabled: entry.enabled, tooltip, tooltipTitle,
              tooltipIcon: entry.key === 'menu_settings' ? 'info' : undefined,
              showTooltipAlways: entry.key === 'menu_settings',
              onClick: entry.onClick });
        if (entry.key === 'menu_continue_game') {
            continueButton = handle;
        }
        nextY += MENU_BUTTON_PITCH;
    }
}
