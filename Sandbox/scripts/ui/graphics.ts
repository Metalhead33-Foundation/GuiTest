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
        y: 56,
        width: Layout.BUTTON_WIDTH,
        height: 64
    });
    Screens.addLabel(screen, {
        key: 'graphics_hint',
        role: 'placeholder',
        x: Layout.MARGIN,
        y: 126,
        width: Layout.UI.width - 2 * Layout.MARGIN,
        height: 32
    });

    const rendererY = 190;
    Screens.addLabel(screen, {
        key: 'graphics_renderer',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: rendererY,
        width: Math.max(Layout.SLIDER_X - 2 * Layout.MARGIN, 120),
        height: Layout.ROW_HEIGHT
    });
    try {
        const renderer = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: rendererY,
            width: Layout.SLIDER_WIDTH + 36,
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

    const textureY = rendererY + 70;
    Screens.addLabel(screen, {
        key: 'graphics_texture_quality',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: textureY,
        width: Math.max(Layout.SLIDER_X - 2 * Layout.MARGIN, 120),
        height: Layout.ROW_HEIGHT
    });
    try {
        const texture = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: textureY,
            width: Layout.SLIDER_WIDTH + 36,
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

    const antialiasY = textureY + 70;
    Screens.addLabel(screen, {
        key: 'graphics_antialiasing',
        role: 'label',
        align: 'right',
        x: Layout.MARGIN,
        y: antialiasY,
        width: Math.max(Layout.SLIDER_X - 2 * Layout.MARGIN, 120),
        height: Layout.ROW_HEIGHT
    });
    try {
        const antialias = new GUI.ComboBox({
            x: Layout.SLIDER_X,
            y: antialiasY,
            width: Layout.SLIDER_WIDTH + 36,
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

    Screens.addLabel(screen, {
        key: 'graphics_note',
        role: 'placeholder',
        x: Layout.MARGIN,
        y: antialiasY + 62,
        width: Layout.UI.width - 2 * Layout.MARGIN,
        height: 48
    });
    Screens.addButton(screen, 'menu_back',
        { x: Layout.COLUMN_X, y: antialiasY + 132, width: Layout.BUTTON_WIDTH,
          height: Layout.BUTTON_HEIGHT },
        { enabled: true, onClick: () => Screens.showScreen('settings') });
}
