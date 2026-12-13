// The `Audio` module: a one-shot sound and a streaming module player.

declare namespace Audio {
    interface SoundLike {
        readonly valid: boolean;
        readonly duration: number;
        volume: number;
        play(): boolean;
    }

    interface ModuleLike {
        readonly valid: boolean;
        readonly status: string;
        volume: number;
        playing: boolean;
        paused: boolean;
        repeating: boolean;
        cursor: number;
        stop(): void;
    }

    interface SoundOptions {
        volume?: number;
    }

    interface ModuleOptions {
        volume?: number;
        repeating?: boolean;
        playing?: boolean;
    }
}

declare const Audio: {
    Sound: new (path: string, options?: Audio.SoundOptions) => Audio.SoundLike;
    Module: new (path: string, options?: Audio.ModuleOptions) => Audio.ModuleLike;
};

export = Audio;
