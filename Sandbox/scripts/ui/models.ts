// A screen that proves the two delegation paths:
//
// * `model` is a `GUI.ListModel` - a native `AbstractListModel` whose every virtual
//   call lands in the closures below. Reversing `rows` and calling `model.reset()` is
//   the whole notification path.
// * `stepper` is a `GUI.Widget` composed of three native children (`TextInput` and two
//   `CheckBox`es created with `attach: false`). The scene sees one widget; its clicks
//   are forwarded to the child under the pointer.

import * as GUI from 'GUI';
import { t } from '../lib/localization';
import { screens, addLabel, addButton } from './screens';

const initialRows = ['Alpha', 'Beta', 'Gamma', 'Delta', 'Epsilon', 'Zeta', 'Eta', 'Theta'];

let rows = initialRows.slice();
let model: GUI.ListModel;
let editor: GUI.TextInput;
let stepper: GUI.Widget;
let plusButton: GUI.Button;
let plusLabel: GUI.Label;
let value = 0;

function renderValue(): void {
    editor.text = `${value}`;
}

/** Adds a small value readout next to or underneath a control. */
function readout(x: number, y: number, width: number, height: number,
                 text: string, align: 'left' | 'centre' | 'right' = 'left'): GUI.Label {
    return addLabel(screens.models, {
        text, role: 'label', align, x, y, width, height
    });
}

/** Formats a floating readout; integer controls pass a whole number. */
function format(value: number, decimals = 0): string {
    return decimals > 0 ? value.toFixed(decimals) : `${Math.round(value)}`;
}

export function build(): void {
    const screen = screens.models;

    addLabel(screen, {
        key: 'models_title',
        role: 'heading',
        align: 'centre',
        x: 160,
        y: 48,
        width: 480,
        height: 56
    });
    addLabel(screen, {
        key: 'models_hint',
        role: 'placeholder',
        align: 'centre',
        x: 96,
        y: 104,
        width: 608,
        height: 28
    });

    model = new GUI.ListModel({
        rowCount: () => rows.length,
        data: (row: number, column: number, role: number, roleName: string) => {
            if (column !== 0 || roleName !== 'display') return null;
            return rows[row] ?? '';
        },
        flags: () => GUI.ItemFlag.Selectable | GUI.ItemFlag.Enabled
    });
    const listBox = new GUI.ListBox({
        x: 48, y: 144, width: 360, height: 136, model
    });
    screen.widgets.push(listBox);

    // Two continuous sliders. The horizontal one is the ordinary floating form; the vertical
    // one shares the same range model and differs only in orientation.
    const floatHorizontal = new GUI.Slider({
        x: 48, y: 292, width: 240, height: 24, min: 0, max: 1, step: 0.01,
        value: 0.5, look: 'gold'
    });
    const floatHorizontalOut = readout(296, 286, 104, 28, format(0.5, 2));
    floatHorizontal.onChange = (value: number) => {
        floatHorizontalOut.text = format(value, 2);
    };
    screen.widgets.push(floatHorizontal);

    // Explicit stops are the integer/gear-like form: four permitted values, four detents.
    const intHorizontal = new GUI.Slider({
        x: 48, y: 320, width: 240, height: 24, values: [1, 5, 15, 100],
        value: 5, look: 'plain'
    });
    const intHorizontalOut = readout(296, 314, 104, 28, format(5));
    intHorizontal.onChange = (value: number) => {
        intHorizontalOut.text = format(value);
    };
    screen.widgets.push(intHorizontal);

    // Vertical counterparts. They demonstrate that detents and pointer mapping are orientation
    // independent: the fractions run bottom-to-top for both the floating and stopped forms.
    const floatVertical = new GUI.Slider({
        x: 440, y: 144, width: 40, height: 120, orientation: 'vertical',
        min: 0, max: 1, step: 0.01, value: 0.25, look: 'gold'
    });
    const floatVerticalOut = readout(424, 268, 72, 24, format(0.25, 2), 'centre');
    floatVertical.onChange = (value: number) => {
        floatVerticalOut.text = format(value, 2);
    };
    screen.widgets.push(floatVertical);

    const intVertical = new GUI.Slider({
        x: 516, y: 144, width: 40, height: 120, orientation: 'vertical',
        values: [1, 5, 15, 100], value: 15, look: 'plain'
    });
    const intVerticalOut = readout(500, 268, 72, 24, format(15), 'centre');
    intVertical.onChange = (value: number) => {
        intVerticalOut.text = format(value);
    };
    screen.widgets.push(intVertical);

    // A dial is the same RangeValue with an angle gesture. The first is continuous; the second
    // uses the same stops as the toothed sliders, so its four ticks are its four legal values.
    const floatDial = new GUI.Dial({
        x: 600, y: 144, width: 140, height: 140, min: 0, max: 100,
        step: 1, value: 50, ticks: 9
    });
    const floatDialOut = readout(600, 288, 140, 24, format(50), 'centre');
    floatDial.onChange = (value: number) => {
        floatDialOut.text = format(value);
    };
    screen.widgets.push(floatDial);

    const stoppedDial = new GUI.Dial({
        x: 600, y: 320, width: 140, height: 140, values: [1, 5, 15, 100],
        value: 15, ticks: 4
    });
    const stoppedDialOut = readout(600, 464, 140, 24, format(15), 'centre');
    stoppedDial.onChange = (value: number) => {
        stoppedDialOut.text = format(value);
    };
    screen.widgets.push(stoppedDial);

    // The policy is a property of the list, not a second widget: `scroll` clips and scrolls,
    // `truncate` clips and never moves the viewport, `expand` is the legacy unclipped mode.
    const truncate = new GUI.CheckBox({
        x: 48, y: 400, width: 280, height: 30,
        text: t('models_truncate'), checked: false
    });
    truncate.onChange = (checked: boolean) => {
        listBox.overflow = checked ? 'truncate' : 'scroll';
    };
    screen.widgets.push(truncate);

    // A numeric stepper built from existing controls. The readout is a `TextInput` with an
    // integer input mode, so it accepts digits and a sign but rejects ordinary text; the two
    // steps are push buttons with centred labels.
    editor = new GUI.TextInput({
        x: 48, y: 352, width: 120, height: 36, text: `${value}`, attach: false,
        inputMode: 'integer'
    });
    editor.onChange = (text: string) => {
        const parsed = Number.parseInt(text, 10);
        if (Number.isFinite(parsed)) {
            value = parsed;
        }
    };
    const minus = new GUI.Button({
        x: 180, y: 352, width: 48, height: 36, attach: false
    });
    addLabel(screen, {
        text: '-', role: 'label', align: 'centre', x: 180, y: 352, width: 48, height: 36
    });
    const plus = new GUI.Button({
        x: 236, y: 352, width: 48, height: 36, attach: false
    });
    plusLabel = addLabel(screen, {
        text: '+', role: 'label', align: 'centre', x: 236, y: 352, width: 48, height: 36
    });
    plusButton = plus;
    minus.onClick = () => {
        value -= 1;
        renderValue();
    };
    plus.onClick = () => {
        value += 1;
        renderValue();
    };
    const stepperWidget = new GUI.Widget({
        x: 48, y: 352, width: 236, height: 36,
        children: [editor, minus, plus]
    });
    stepper = stepperWidget;
    screen.widgets.push(stepper);

    addButton(screen, 'models_reverse',
        { x: 48, y: 438, width: 280, height: 30 },
        { enabled: true, onClick: () => {
            rows = rows.slice().reverse();
            model.reset();
        } });
    addButton(screen, 'models_remove_step',
        { x: 48, y: 476, width: 280, height: 30 },
        { enabled: true, onClick: () => {
            // Exercises the dynamic child list: the composite keeps working with one fewer
            // child, and the removed button is no longer part of its hit-test path.
            if (stepper.removeChild(plusButton)) {
                plusLabel.hidden = true;
            }
        } });
}
