// Module-local ES metadata. The loader installs the virtual `/scripts/...` URL on
// `import.meta`, so this is also the smallest possible smoke test for the relative-specifier
// loader: `main.ts` imports this file relatively and prints what the loader installed.

export function describeModulePath(): string {
    const url = import.meta.url;
    const slash = url.lastIndexOf('/');
    const directory = slash >= 0 ? url.slice(0, slash) : '';
    return `${directory} <- ${url}`;
}
