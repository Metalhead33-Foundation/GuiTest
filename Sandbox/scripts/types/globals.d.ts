// Globals the host installs on the JavaScript global object before a script runs.
// They are not imports: `print` writes to stdout and `console.log` forwards to it.

declare function print(...values: unknown[]): void;

/** The virtual `/scripts/...` URL the QuickJS module loader installs on each module. */
interface ImportMeta {
    readonly url: string;
}

declare const console: {
    log(...values: unknown[]): void;
};

/** Runs a file as a classic script and returns its result value. */
declare function dofile(path: string): unknown;
