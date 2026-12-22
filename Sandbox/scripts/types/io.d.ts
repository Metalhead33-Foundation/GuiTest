// The `IO` module: read-only queries over the mounted resource filesystem.

export function exists(path: string): boolean;
export function isFile(path: string): boolean;
export function isDirectory(path: string): boolean;
