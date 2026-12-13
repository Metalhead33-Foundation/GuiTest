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
let plusButton: GUI.CheckBox;
let value = 0;

function renderValue(): void {
    editor.text = `${value}`;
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
        x: 48, y: 144, width: 704, height: 176, model
    });
    screen.widgets.push(listBox);

    // The policy is a property of the list, not a second widget: `scroll` clips and scrolls,
    // `truncate` clips and never moves the viewport, `expand` is the legacy unclipped mode.
    const truncate = new GUI.CheckBox({
        x: 48, y: 408, width: 280, height: 32,
        text: t('models_truncate'), checked: false
    });
    truncate.onChange = (checked: boolean) => {
        listBox.overflow = checked ? 'truncate' : 'scroll';
    };
    screen.widgets.push(truncate);

    // A numeric stepper built from existing controls. The readout is a `TextInput` with an
    // integer input mode, so it accepts digits and a sign but rejects ordinary text; the two
    // steps are check boxes used as captioned buttons.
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
    const minus = new GUI.CheckBox({
        x: 180, y: 352, width: 48, height: 36, text: '-', attach: false
    });
    const plus = new GUI.CheckBox({
        x: 236, y: 352, width: 48, height: 36, text: '+', attach: false
    });
    plusButton = plus;
    minus.onChange = (checked: boolean) => {
        if (!checked) return;
        value -= 1;
        renderValue();
        minus.checked = false;
    };
    plus.onChange = (checked: boolean) => {
        if (!checked) return;
        value += 1;
        renderValue();
        plus.checked = false;
    };
    const stepperWidget = new GUI.Widget({
        x: 48, y: 352, width: 236, height: 36,
        children: [editor, minus, plus]
    });
    stepper = stepperWidget;
    screen.widgets.push(stepper);

    addButton(screen, 'models_reverse',
        { x: 380, y: 352, width: 220, height: 40 },
        { enabled: true, onClick: () => {
            rows = rows.slice().reverse();
            model.reset();
        } });
    addButton(screen, 'models_remove_step',
        { x: 380, y: 408, width: 220, height: 32 },
        { enabled: true, onClick: () => {
            // Exercises the dynamic child list: the composite keeps working with one fewer
            // child, and the removed check box is no longer part of its hit-test path.
            stepper.removeChild(plusButton);
        } });
}
