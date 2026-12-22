// Caption helpers shared by the menu modules.
//
// A caption is always a localization *key*: the translation when the table has one,
// the key itself otherwise. That fallback is visible but never empty, which keeps a
// missing translation a cosmetic defect instead of a blank button.

import * as Localization from 'Localization';

/** Caption for a key: the translation when it exists, the key itself otherwise. */
export function t(key: string): string {
    const value = (Localization as unknown as Record<string, unknown>)[key];
    return typeof value === 'string' ? value : Localization.get(key);
}

/** A menu caption whose first letter is the mnemonic (`&Game`). */
export function mnemonic(key: string): string {
    return `&${t(key)}`;
}
