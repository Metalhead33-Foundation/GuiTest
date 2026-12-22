// Sandbox menu: the composition root.
//
// Everything the player sees is declared in the modules under `scripts/`: `lib/` holds
// the localization and canvas helpers, `audio/` owns the sound state and `ui/` builds
// the screens and the menu bar. This file only chooses the order: the sound first (the
// settings screen reads its volumes), then the screens, then the bar that can switch
// between them.
//
// Two rules keep the modules free of things that belong in C++:
//
// * No visible string is written literally. Every caption is a localization key read
//   through `lib/localization`; a key the table does not have falls back to the key
//   itself, which is visible but never empty.
// * No layout constant pretends to be a theme. Captions take their font, size and
//   colour from the theme through `element: 'button'` / `role: 'heading'`, so a new
//   theme restyles the menu without touching a script.
//
// This file is an ES module like every other one: tsc emits native `import`/`export`
// statements, and QuickJS resolves the bare names (`GUI`, `System`, ...) to the C
// modules that `JS::Core` registers and relative specifiers to the files under
// `build/<config>/Sandbox/scripts`.

import * as Localization from 'Localization';
import * as System from 'System';
import * as Sound from './audio/sound';
import * as Screens from './ui/screens';
import * as Menu from './ui/menu';
import * as Settings from './ui/settings';
import * as Graphics from './ui/graphics';
import * as Models from './ui/models';
import * as MenuBar from './ui/menu-bar';
import * as ModulePath from './lib/module-path';

print(`Localization: ${Localization.count} key(s) loaded`);
print(`Module paths: ${ModulePath.describeModulePath()}`);

Sound.initialise();

// The theme's stone tile is the menu background; the shell suppresses it while the 3D
// scene is playing and under the loading cover.
System.setBackground('BACKGROUND');

Menu.build();
Settings.buildMenu();
Settings.build();
Graphics.build();
Models.build();
MenuBar.build();
Settings.buildFooter();

// Start on the menu; the settings screen exists but is hidden.
Screens.showScreen('menu');
print(`Menu ready: ${Screens.screens.menu.widgets.length + Screens.screens.settings.widgets.length} widget(s)`);
