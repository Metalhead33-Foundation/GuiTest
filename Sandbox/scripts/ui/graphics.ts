// Renderer and texture-budget screen. The choices are stored in `[Graphics]` so the C++
// renderer reads them at scene creation; this screen is pure TypeScript and the C++ side
// only supplies `System.setConfig`.
//
// "Deferred" is deliberately visible now so the configuration key exists before the
// deferred renderer lands. Selecting it stores the value and the renderer logs that it is
// falling back to forward until the G-buffer path is implemented.

import * as GUI from 'GUI';
import * as CONFIG from 'CONFIG';
import * as System from 'System';
import * as Layout from '../lib/layout';
import * as Localization from '../lib/localization';
import * as Screens from './screens';

interface RendererChoice {
    value: string;
    key: string;
}

interface TextureChoice {
    size: number;
    key: string;
}

interface AntialiasChoice {
    value: string;
    key: string;
}

const ANTIALIAS_CHOICES: AntialiasChoice[] = [
    { value: 'off', key: 'graphics_antialias_off' },
    { value: 'fxaa', key: 'graphics_antialias_fxaa' }
];

const RENDERERS: RendererChoice[] = [
    { value: 'forward', key: 'graphics_renderer_forward' },
    { value: 'deferred', key: 'graphics_renderer_deferred' }
];

export const TEXTURE_CHOICES: TextureChoice[] = [
    { size: 512, key: 'graphics_texture_low' },
    { size: 1024, key: 'graphics_texture_medium' },
    { size: 2048, key: 'graphics_texture_high' }
];

function rendererIndex(): number {
    const current = CONFIG.Graphics?.sRenderer ?? 'forward';
    const index = RENDERERS.findIndex(choice => choice.value === current);
    return index >= 0 ? index : 0;
}

function textureIndex(): number {
    const current = CONFIG.Graphics?.uTextureSize ?? 1024;
    const index = TEXTURE_CHOICES.findIndex(choice => choice.size === current);
    return index >= 0 ? index : 1;
}

function antialiasIndex(): number {
    const current = CONFIG.Graphics?.sAntiAliasing ?? 'off';
    const index = ANTIALIAS_CHOICES.findIndex(choice => choice.value === current);
    return index >= 0 ? index : 0;
}

export function build(): void {
    const screen = Screens.screens.graphics;

    Screens.addLabel(screen, {
        key: 'graphics_title',
        role: 'heading',
        x: Layout.COLUMN_X,
        y: 44,
        width: Layout.BUTTON_WIDTH,
        height: 56
    });
    Screens.addLabel(screen, {
        key: 'graphics_hint',
        role: 'placeholder',
        x: Layout.MARGIN,
        y: 102,
        width: Layout.UI.width - 2 * Layout.MARGIN,
        height: 28
    });

    const labelWidth = Math.max(Layout.SLIDER_X - 2 * Layout.MARGIN, 120);
    const comboWidth = Layout.SLIDER_WIDTH + 60;
    const rowPitch = 54;

    // Runtime-discovered Kaldi backend selector (no hardcoded backend list).
    const backendY = 148;
    Screens.addLabel(screen, {
        key: 'graphics_backend',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: backendY,
        width: labelWidth,
        height: Layout.ROW_HEIGHT
    });
    try {
        const backends = System.kaldiBackends();
        const configured = CONFIG.Graphics?.sBackendLibrary ?? 'libKaldiGL.so';
        let selectedBackend = backends.findIndex(entry => entry.fileName === configured);
        if (selectedBackend < 0 && backends.length > 0) {
            selectedBackend = 0;
        }
        const backendPicker = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: backendY,
            width: comboWidth,
            items: backends.map(entry => entry.name),
            selected: selectedBackend,
            enabled: backends.length > 0
        });
        backendPicker.onChange = function (index: number) {
            const choice = backends[index];
            if (choice === undefined) return;
            try {
                System.setConfig('Graphics', 'sBackendLibrary', choice.fileName);
            } catch (error) {
                print(`Could not store the graphics backend: ${error}`);
            }
        };
        screen.widgets.push(backendPicker);
    } catch (error) {
        print(`Graphics backend picker unavailable: ${error}`);
    }

    const rendererY = backendY + rowPitch;
    Screens.addLabel(screen, {
        key: 'graphics_renderer',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: rendererY,
        width: labelWidth,
        height: Layout.ROW_HEIGHT
    });
    try {
        const renderer = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: rendererY,
            width: comboWidth,
            items: RENDERERS.map(choice => Localization.t(choice.key)),
            selected: rendererIndex()
        });
        renderer.onChange = function (index: number) {
            const choice = RENDERERS[index];
            if (choice === undefined) return;
            try {
                System.setConfig('Graphics', 'sRenderer', choice.value);
            } catch (error) {
                print(`Could not store the renderer: ${error}`);
            }
        };
        screen.widgets.push(renderer);
    } catch (error) {
        print(`Renderer picker unavailable: ${error}`);
    }

    const textureY = rendererY + rowPitch;
    Screens.addLabel(screen, {
        key: 'graphics_texture_quality',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: textureY,
        width: labelWidth,
        height: Layout.ROW_HEIGHT
    });
    try {
        const texture = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: textureY,
            width: comboWidth,
            items: TEXTURE_CHOICES.map(choice => Localization.t(choice.key)),
            selected: textureIndex()
        });
        texture.onChange = function (index: number) {
            const choice = TEXTURE_CHOICES[index];
            if (choice === undefined) return;
            try {
                System.setConfig('Graphics', 'uTextureSize', choice.size);
            } catch (error) {
                print(`Could not store the texture quality: ${error}`);
            }
        };
        screen.widgets.push(texture);
    } catch (error) {
        print(`Texture quality picker unavailable: ${error}`);
    }

    const antialiasY = textureY + rowPitch;
    Screens.addLabel(screen, {
        key: 'graphics_antialiasing',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: antialiasY,
        width: labelWidth,
        height: Layout.ROW_HEIGHT
    });
    try {
        const antialias = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: antialiasY,
            width: comboWidth,
            items: ANTIALIAS_CHOICES.map(choice => Localization.t(choice.key)),
            selected: antialiasIndex()
        });
        antialias.onChange = function (index: number) {
            const choice = ANTIALIAS_CHOICES[index];
            if (choice === undefined) return;
            try {
                System.setConfig('Graphics', 'sAntiAliasing', choice.value);
            } catch (error) {
                print(`Could not store the anti-aliasing mode: ${error}`);
            }
        };
        screen.widgets.push(antialias);
    } catch (error) {
        print(`Anti-aliasing picker unavailable: ${error}`);
    }

    const waterY = antialiasY + rowPitch;
    try {
        const fancyWater = new GUI.CheckBox({
            x: 180,
            y: waterY,
            width: Layout.UI.width - 2 * 180,
            height: 32,
            text: Localization.t('graphics_fancy_water'),
            checked: Boolean(CONFIG.Graphics?.bFancyWater ?? false)
        });
        fancyWater.onChange = function (checked: boolean) {
            try {
                System.setConfig('Graphics', 'bFancyWater', checked);
            } catch (error) {
                print(`Could not store the water option: ${error}`);
            }
        };
        screen.widgets.push(fancyWater);
    } catch (error) {
        print(`Water toggle unavailable: ${error}`);
    }

    Screens.addLabel(screen, {
        key: 'graphics_note',
        role: 'placeholder',
        x: Layout.MARGIN,
        y: waterY + 46,
        width: Layout.UI.width - 2 * Layout.MARGIN,
        height: 44
    });
    Screens.addButton(screen, 'menu_back',
        { x: Layout.COLUMN_X, y: waterY + 104, width: Layout.BUTTON_WIDTH,
          height: Layout.BUTTON_HEIGHT },
        { enabled: true, onClick: () => Screens.showScreen('settings') });
}
