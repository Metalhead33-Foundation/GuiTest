// The `random` module: one seeded engine class per standard engine name. The sandbox menu
// does not use it, so the shape is deliberately open; a module that needs a generator can
// narrow it locally.

declare namespace random {
    interface Engine {
        generate(): number;
        discard(count: number): void;
        min(): number;
        max(): number;
    }
}

declare const random: {
    readonly [name: string]: {
        new (seed?: number): random.Engine;
        create(seed?: number): random.Engine;
        min(): number;
        max(): number;
    };
};

export = random;
