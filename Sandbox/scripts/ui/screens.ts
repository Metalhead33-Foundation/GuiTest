// Screens: the set of widgets and captions that are shown or hidden together.
//
// Nothing is destroyed when switching, so going back is instant and the sliders keep
// their state. `addButton` is the one place the click sound is wired in: a disabled
// entry cannot be clicked, which is the same as "only enabled widgets click".

import * as GUI from 'GUI';
import * as Sound from '../audio/sound';

export interface Screen {
    widgets: GUI.WidgetHandle[];
    labels: GUI.Label[];
}

export const screens: Record<string, Screen> = {
    menu: { widgets: [], labels: [] },
    settings: { widgets: [], labels: [] },
    settingsGame: { widgets: [], labels: [] },
    graphics: { widgets: [], labels: [] },
    models: { widgets: [], labels: [] }
};

export interface Rect {
    x: number;
    y: number;
    width: number;
    height: number;
}

export interface ButtonEntry {
    enabled?: boolean;
    tooltip?: string;
    tooltipTitle?: string;
    tooltipIcon?: 'info' | 'warning' | 'error';
    showTooltipAlways?: boolean;
    onClick?: () => void;
}

export interface ScreenButton {
    button: GUI.Button;
    caption: GUI.Label;
    /** Enables or disables the button and switches its caption between active and muted. */
    setEnabled(enabled: boolean): void;
}

export function addButton(screen: Screen, captionKey: string, rect: Rect,
                          options: ButtonEntry = {}): ScreenButton {
    const enabled = options.enabled ?? true;
    const button = new GUI.Button({
        x: rect.x, y: rect.y, width: rect.width, height: rect.height, enabled,
        tooltip: options.tooltip,
        tooltipTitle: options.tooltipTitle,
        tooltipIcon: options.tooltipIcon,
        showTooltipAlways: options.showTooltipAlways
    });
    // A disabled entry cannot be clicked, so its caption has to look the part. The
    // theme carries a muted style for that job, which is why the *role* changes
    // instead of a colour being hard-coded here.
    const caption = new GUI.Label({
        key: captionKey,
        role: enabled ? 'label' : 'placeholder',
        x: rect.x,
        y: rect.y,
        width: rect.width,
        height: rect.height
    });
    const handler = options.onClick;
    button.onClick = function () {
        Sound.playClick();
        if (handler) handler();
    };
    screen.widgets.push(button);
    screen.labels.push(caption);
    return {
        button,
        caption,
        setEnabled(value: boolean) {
            button.enabled = value;
            caption.setRole(value ? 'label' : 'placeholder');
        }
    };
}

export function addLabel(screen: Screen, options: GUI.LabelOptions): GUI.Label {
    const label = new GUI.Label(options);
    screen.labels.push(label);
    return label;
}

/** Shows one screen and hides the other. */
export function showScreen(name: string): void {
    for (const [key, screen] of Object.entries(screens)) {
        const visible = key === name;
        for (const widget of screen.widgets) widget.hidden = !visible;
        for (const label of screen.labels) label.hidden = !visible;
    }
}
