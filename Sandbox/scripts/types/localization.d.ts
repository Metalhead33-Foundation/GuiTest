// The `Localization` module: one property per key plus the accessors every caption path
// uses. `[key]` is `unknown` because a key may collide with a method name.

interface LocalizationTable {
    readonly count: number;
    get(key: string): string;
    [key: string]: unknown;
}

declare const Localization: LocalizationTable;
export = Localization;
