// The `Localization` module: one named export per key plus the accessors every caption
// path uses. The source keys are dynamic, so scripts cast the namespace when they index it
// directly; `get` is the typed accessor and answers with the key when the table lacks it.

export const count: number;
export function get(key: string): string;
