// Globals the host installs on the JavaScript global object before a script runs.
// They are not imports: `print` writes to stdout and `console.log` forwards to it.

declare function print(...values: unknown[]): void;

/** The virtual `/scripts/...` path of the current CommonJS module. */
declare const __filename: string;
/** The `/scripts/...` directory of the current CommonJS module. */
declare const __dirname: string;

declare const console: {
    log(...values: unknown[]): void;
};

/** Runs a file as a classic script and returns its result value. */
declare function dofile(path: string): unknown;
