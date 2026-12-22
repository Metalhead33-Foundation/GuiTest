// The `random` module: one seeded engine class per standard engine name. The sandbox menu
// does not use it, so the shape is deliberately open; a module that needs a generator can
// narrow it locally.

export interface Engine {
    generate(): number;
    discard(count: number): void;
    min(): number;
    max(): number;
}

// The native module exports one named binding per engine class; its names are dynamic, so
// the declaration exposes the default record and future consumers index that by engine name.
const random: {
    readonly [name: string]: {
        new (seed?: number): Engine;
        create(seed?: number): Engine;
        min(): number;
        max(): number;
    };
};

export default random;
