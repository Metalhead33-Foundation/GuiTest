// Screens: the set of widgets and captions that are shown or hidden together.
//
// Nothing is destroyed when switching, so going back is instant and the sliders keep
// their state. `addButton` is the one place the click sound is wired in: a disabled
// entry cannot be clicked, which is the same as "only enabled widgets click".

const GUI = require('GUI');
const Sound = require('audio/sound');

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
    button.onClick = function () {
        Sound.playClick();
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

exports.screens = screens;
exports.addButton = addButton;
exports.addLabel = addLabel;
exports.showScreen = showScreen;
