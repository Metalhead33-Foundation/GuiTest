// Handwritten declarations for the `GUI` module. They document the native surface the
// C++ wrappers register in `Sandbox/JS/Wrappers/GUI/`; the compiler checks the TypeScript
// sources against them, and QuickJS exposes the same names as ES module exports.

export interface Texture {
    readonly width: number;
    readonly height: number;
    readonly path: string;
}

export interface CanvasRect {
    x?: number;
    y?: number;
    width?: number;
    height?: number;
}

/** The part of every native widget the screen arrays and a composite widget need. */
export interface WidgetHandle {
    hidden: boolean;
    remove(): void;
}

export type LabelAlign = 'left' | 'centre' | 'right';

export interface LabelOptions extends CanvasRect {
    text?: string;
    key?: string;
    element?: string;
    role?: string;
    style?: Record<string, string | number | boolean>;
    align?: LabelAlign;
    scale?: number;
    hidden?: boolean;
}

export class Label {
    text: string;
    key: string;
    hidden: boolean;
    constructor(options: LabelOptions);
    box(x: number, y: number, width: number, height: number): void;
    setRole(role: string): void;
    remove(): void;
}

export interface ButtonOptions extends CanvasRect {
    enabled?: boolean;
    hidden?: boolean;
    colours?: number[][];
    texture?: Texture;
    uv?: number[] | number[][];
    element?: string;
    tooltip?: string;
    tooltipTitle?: string;
    tooltipIcon?: 'info' | 'warning' | 'error';
    showTooltipAlways?: boolean;
    /** False keeps the widget out of the scene; a composite widget owns it instead. */
    attach?: boolean;
}

export class Button implements WidgetHandle {
    x: number;
    y: number;
    width: number;
    height: number;
    enabled: boolean;
    hidden: boolean;
    readonly hovered: boolean;
    readonly pressed: boolean;
    onClick: (() => void) | null;
    constructor(options?: ButtonOptions);
    remove(): void;
}

export interface SliderOptions extends CanvasRect {
    orientation?: 'horizontal' | 'vertical';
    look?: 'gold' | 'plain' | 'wedge';
    min?: number;
    max?: number;
    step?: number;
    value?: number;
    /** Explicit stops; at least two entries make this the integer/gear-like form. */
    values?: number[];
    /** Optional fill/level indicator; `none` is the default. */
    fill?: 'none' | 'wedge';
    tickFrequency?: number;
    tickStyle?: 'none' | 'above' | 'below' | 'both';
    enabled?: boolean;
    hidden?: boolean;
    attach?: boolean;
}

export class Slider implements WidgetHandle {
    value: number;
    readonly min: number;
    readonly max: number;
    /** Explicit stops; assigning an empty list restores the continuous range. */
    values: number[];
    /** Fill/level indicator; `none` by default. */
    fill: 'none' | 'wedge';
    readonly discrete: boolean;
    readonly stopCount: number;
    tickFrequency: number;
    tickStyle: 'none' | 'above' | 'below' | 'both';
    enabled: boolean;
    hidden: boolean;
    onChange: ((value: number) => void) | null;
    constructor(options?: SliderOptions);
    remove(): void;
}

export interface DialOptions extends CanvasRect {
    min?: number;
    max?: number;
    step?: number;
    value?: number;
    /** Explicit stops; at least two entries make this the gear-like form. */
    values?: number[];
    ticks?: number;
    /** Sweep angles in degrees; the default is 135 (7:30) to 405 (4:30). */
    startAngle?: number;
    endAngle?: number;
    enabled?: boolean;
    hidden?: boolean;
    attach?: boolean;
}

export class Dial implements WidgetHandle {
    value: number;
    readonly min: number;
    readonly max: number;
    /** Explicit stops; assigning an empty list restores the continuous range. */
    values: number[];
    readonly discrete: boolean;
    readonly stopCount: number;
    ticks: number;
    enabled: boolean;
    hidden: boolean;
    onChange: ((value: number) => void) | null;
    constructor(options?: DialOptions);
    remove(): void;
}

export interface Resolution {
    readonly width: number;
    readonly height: number;
}

export interface LayoutOptions {
    width?: number;
    height?: number;
    uiScale?: number;
    minScale?: number;
    maxScale?: number;
    mode?: string;
}

/** The virtual canvas every coordinate in a screen is expressed in. */
export class Layout {
    readonly width: number;
    readonly height: number;
    uiScale: number;
    readonly scale: number;
    readonly aspect: number;
    readonly visibleWidth: number;
    readonly visibleHeight: number;
    readonly mode: string;
    readonly resolution: Resolution;
    constructor(options?: LayoutOptions);
    x(fraction: number): number;
    y(fraction: number): number;
    w(fraction: number): number;
    h(fraction: number): number;
}

export interface TextInputOptions extends CanvasRect {
    multiline?: boolean;
    hidden?: boolean;
    placeholder?: string;
    text?: string;
    focused?: boolean;
    attach?: boolean;
    inputMode?: 'text' | 'integer' | 'decimal' | 'hex';
}

export class TextInput implements WidgetHandle {
    text: string;
    placeholder: string;
    inputMode: 'text' | 'integer' | 'decimal' | 'hex';
    readonly focused: boolean;
    hidden: boolean;
    onChange: ((text: string) => void) | null;
    constructor(options?: TextInputOptions);
    remove(): void;
}

export interface CheckBoxOptions extends CanvasRect {
    text?: string;
    checked?: boolean;
    enabled?: boolean;
    hidden?: boolean;
    attach?: boolean;
}

export class CheckBox implements WidgetHandle {
    checked: boolean;
    text: string;
    enabled: boolean;
    hidden: boolean;
    onChange: ((checked: boolean) => void) | null;
    constructor(options?: CheckBoxOptions);
    remove(): void;
}

export interface ComboBoxOptions extends CanvasRect {
    items?: string[];
    selected?: number;
    enabled?: boolean;
    hidden?: boolean;
    attach?: boolean;
}

export class ComboBox implements WidgetHandle {
    index: number;
    readonly text: string;
    readonly items: string[];
    readonly open: boolean;
    enabled: boolean;
    hidden: boolean;
    onChange: ((index: number) => void) | null;
    constructor(options?: ComboBoxOptions);
    remove(): void;
}

export interface MenuItemDefinition {
    text?: string;
    key?: string;
    command?: string;
    separator?: boolean;
    enabled?: boolean;
    items?: MenuItemDefinition[];
}

export interface MenuDefinition {
    title?: string;
    key?: string;
    items: MenuItemDefinition[];
}

export interface MenuBarOptions extends CanvasRect {
    titleWidth?: number;
    hidden?: boolean;
    fullWidth?: boolean;
    menus?: MenuDefinition[];
}

export class MenuBar implements WidgetHandle {
    readonly open: boolean;
    readonly index: number;
    readonly menuCount: number;
    hidden: boolean;
    onCommand: ((command: string) => void) | null;
    constructor(options?: MenuBarOptions);
    openMenu(index: number): void;
    closeMenu(): void;
    remove(): void;
}

export interface PaneOptions {
    text?: string;
    align?: LabelAlign;
    element?: string;
    role?: string;
}

export interface SplitterOptions extends CanvasRect {
    orientation?: 'horizontal' | 'vertical';
    thickness?: number;
    minSize?: number;
    minExtra?: number;
    ratio?: number;
    position?: number;
    tabStop?: boolean;
    hidden?: boolean;
    first?: PaneOptions;
    second?: PaneOptions;
}

export class Splitter implements WidgetHandle {
    ratio: number;
    position: number;
    hidden: boolean;
    constructor(options?: SplitterOptions);
    remove(): void;
}

/** Numeric role constants; a script passes the number through to its `data` callback. */
export const ItemRole: {
    readonly Display: 0;
    readonly Decoration: 1;
    readonly Edit: 2;
    readonly ToolTip: 3;
    readonly CheckState: 4;
    readonly TextAlignment: 5;
    readonly Background: 6;
    readonly Foreground: 7;
    readonly SizeHint: 8;
    readonly User: 256;
};

/** Numeric capability bits; `flags` may also return the string names. */
export const ItemFlag: {
    readonly NoFlags: 0;
    readonly Selectable: 1;
    readonly Editable: 2;
    readonly Enabled: 4;
    readonly Checkable: 8;
    readonly DragEnabled: 16;
    readonly DropEnabled: 32;
    readonly UserCheckable: 64;
};

export interface ItemIndex {
    readonly row: number;
    readonly column: number;
}

export type ItemDataValue =
    | string
    | number
    | boolean
    | null
    | undefined
    | [number, number, number, number]
    | { colour: [number, number, number, number] }
    | { checkState: number }
    | { text: string };

export interface ItemModelOptions {
    rowCount(parent?: ItemIndex | null): number;
    data(row: number, column: number, role: number, roleName: string): ItemDataValue;
    setData?(row: number, column: number, value: ItemDataValue, role: number): boolean;
    flags?(row: number, column: number): number | string[];
    headerData?(section: number, orientation: 'horizontal' | 'vertical', role: number): string;
}

export interface TableModelOptions extends ItemModelOptions {
    columns: number;
}

/** A flat model with one or more columns, implemented by the script. */
export class ItemModel {
    constructor(options: ItemModelOptions);
    /** Emits the model-reset signal: every index is invalid. */
    reset(): void;
    /** Emits the data-changed signal for an inclusive cell rectangle. */
    dataChanged(topRow: number, leftColumn: number, bottomRow: number, rightColumn: number,
                roles?: number[]): void;
}

/** A flat one-column model; `index()` and `parent()` come from the native list base. */
export class ListModel extends ItemModel {
    constructor(options: ItemModelOptions);
}

/** A flat table with a fixed column count. */
export class TableModel extends ItemModel {
    constructor(options: TableModelOptions);
}

export interface ListBoxOptions extends CanvasRect {
    hidden?: boolean;
    model?: ItemModel;
    selected?: number;
    /** What to do when the rows are taller than the box; default `'scroll'`. */
    overflow?: 'scroll' | 'truncate' | 'expand';
}

/** A vertical list driven by a script-implemented model. */
export class ListBox implements WidgetHandle {
    model: ItemModel | null;
    readonly index: number;
    hidden: boolean;
    overflow: 'scroll' | 'truncate' | 'expand';
    constructor(options?: ListBoxOptions);
    remove(): void;
}

export interface WidgetOptions extends CanvasRect {
    hidden?: boolean;
    tabStop?: boolean;
    /** Child widgets; they must be created with `attach: false`. */
    children?: WidgetHandle[];
    onClick?: (offsetX: number, offsetY: number, button: number, state: number,
               clicks: number) => boolean;
}

/**
 * A composite widget implemented in the script. Its children are ordinary native
 * widgets; this object gives them one rectangle, one click target and one render node.
 */
export class Widget implements WidgetHandle {
    hidden: boolean;
    children: WidgetHandle[];
    onClick: ((offsetX: number, offsetY: number, button: number, state: number,
               clicks: number) => boolean) | null;
    constructor(options?: WidgetOptions);
    remove(): void;
    /** Removes one child from the composite; true when it was in the list. */
    removeChild(child: WidgetHandle): boolean;
}

