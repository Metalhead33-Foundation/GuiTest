// Caption helpers shared by the menu modules.
//
// A caption is always a localization *key*: the translation when the table has one,
// the key itself otherwise. That fallback is visible but never empty, which keeps a
// missing translation a cosmetic defect instead of a blank button.
//
// CommonJS shape: the module exports functions on `exports`, and `require()` shares
// the caller's realm, so every GUI object these functions touch stays a normal object.

const L = require('Localization');

/** Caption for a key: the translation when it exists, the key itself otherwise. */
function t(key) {
    return L[key] !== undefined ? L[key] : L.get(key);
}

/** A menu caption whose first letter is the mnemonic (`&Game`). */
function mnemonic(key) {
    return `&${t(key)}`;
}

exports.t = t;
exports.mnemonic = mnemonic;
