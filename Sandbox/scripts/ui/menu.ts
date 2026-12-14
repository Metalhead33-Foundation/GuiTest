// The main menu: a title and five entries, four of which are real.
//
// The demonstration view is the application's: "New Game" asks for it and gets out of
// the way. The tooltip on Settings exercises the separate title line, the muted role
// and `showTooltipAlways` in one entry.

import System = require('System');
import * as Layout from '../lib/layout';
import * as Localization from '../lib/localization';
import * as Screens from './screens';

interface MenuEntry extends Screens.ButtonEntry {
    key: string;
    enabled: boolean;
}

const entries: MenuEntry[] = [
    { key: 'menu_new_game', enabled: true,
        onClick: () => System.newGame() },
    { key: 'menu_load_game', enabled: false },
    { key: 'menu_settings', enabled: true,
        tooltip: Localization.t('menu_settings_tooltip'),
        tooltipTitle: Localization.t('menu_settings_title'),
        tooltipIcon: 'info', showTooltipAlways: true,
        onClick: () => Screens.showScreen('settings') },
    { key: 'menu_credits', enabled: false },
    { key: 'menu_exit', enabled: true, onClick: () => System.quit() },
    { key: 'menu_graphics', enabled: true, onClick: () => Screens.showScreen('graphics') }
];

export function build(): void {
    const screen = Screens.screens.menu;
    Screens.addLabel(screen, {
        key: 'menu_title',
        role: 'heading',
        align: 'centre',
        x: Layout.COLUMN_X,
        y: 56,
        width: Layout.BUTTON_WIDTH,
        height: 64
    });

    let nextY = 160;
    for (const entry of entries) {
        Screens.addButton(screen, entry.key,
            { x: Layout.COLUMN_X, y: nextY, width: Layout.BUTTON_WIDTH, height: Layout.BUTTON_HEIGHT },
            { enabled: entry.enabled, tooltip: entry.tooltip, tooltipTitle: entry.tooltipTitle,
                tooltipIcon: entry.tooltipIcon, showTooltipAlways: entry.showTooltipAlways,
                onClick: entry.onClick });
        nextY += Layout.ROW_PITCH;
    }
}
