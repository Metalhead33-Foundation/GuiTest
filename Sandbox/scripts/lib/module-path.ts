// Module-local CommonJS metadata. `__dirname` and `__filename` are injected by the loader's
// wrapper, so this is also the smallest possible smoke test for the relative-specifier change:
// `main.ts` imports this file relatively and prints what the loader injected.

export function describeModulePath(): string {
    return `${__dirname} <- ${__filename}`;
}
