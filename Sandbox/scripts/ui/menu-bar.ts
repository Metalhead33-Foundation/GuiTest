// The persistent menu bar: Game, View and Help.
//
// It is global chrome, not part of either screen, so switching screens leaves it in
// place. Its menus are *data*: the wrapper turns each `items` array into a `Menu`, and
// an item with an `items` array is a submenu that opens on the pop-up host's stack.
// `onCommand` receives the identifier each row was authored with, never a row index.
//
// Menu geometry is in window pixels; a fixed title width keeps the headless steps
// stable whatever the localized title length happens to be.

import * as GUI from 'GUI';
import * as System from 'System';
import * as Layout from '../lib/layout';
import * as Localization from '../lib/localization';
import * as Sound from '../audio/sound';
import * as Screens from './screens';
import * as Settings from './settings';

export function build(): void {
    try {
        const menuBar = new GUI.MenuBar({
            x: 0, y: 0, width: Layout.UI.width, height: 30,
            titleWidth: 120,
            fullWidth: true,
            menus: [
                {
                    title: Localization.mnemonic('menu_game'),
                    items: [
                        { text: Localization.mnemonic('menu_settings'), command: 'settings' },
                        { text: Localization.mnemonic('menu_main_menu'), command: 'menu' },
                        { separator: true },
                        { text: Localization.mnemonic('menu_exit'), command: 'quit' }
                    ]
                },
                {
                    title: Localization.mnemonic('menu_view'),
                    items: [
                        { text: Localization.mnemonic('menu_toggle_fullscreen'), command: 'fullscreen' },
                        { separator: true },
                        {
                            text: Localization.mnemonic('menu_resolution_list'),
                            items: Settings.RESOLUTIONS.map(entry => ({
                                text: entry.label,
                                command: `resolution:${entry.width}x${entry.height}`
                            }))
                        }
                    ]
                },
                {
                    title: Localization.mnemonic('menu_help'),
                    items: [
                        { text: Localization.t('menu_models'), command: 'models' },
                        { separator: true },
                        {
                            text: Localization.mnemonic('menu_about'),
                            items: [
                                { text: Localization.t('credits_engine'), command: 'about:engine' },
                                { text: Localization.t('credits_fonts'), command: 'about:fonts' },
                                { text: Localization.t('credits_sounds'), command: 'about:sounds' }
                            ]
                        }
                    ]
                }
            ]
        });
        menuBar.onCommand = function (command: string) {
            Sound.playClick();
            if (command === 'settings') {
                Screens.showScreen('settings');
            } else if (command === 'menu') {
                Screens.showScreen('menu');
            } else if (command === 'quit') {
                System.quit();
            } else if (command === 'fullscreen') {
                Settings.toggleFullscreen();
            } else if (command === 'models') {
                Screens.showScreen('models');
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
}
