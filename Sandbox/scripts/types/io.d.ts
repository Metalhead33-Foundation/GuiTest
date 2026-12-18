// The `IO` module: read-only queries over the mounted resource filesystem.

declare namespace IO {
    function exists(path: string): boolean;
    function isFile(path: string): boolean;
    function isDirectory(path: string): boolean;
}

export = IO;
