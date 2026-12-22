// The `Audio` module: a one-shot sound and a streaming module player.

export interface SoundLike {
    readonly valid: boolean;
    readonly duration: number;
    volume: number;
    play(): boolean;
}

export interface ModuleLike {
    readonly valid: boolean;
    readonly status: string;
    volume: number;
    playing: boolean;
    paused: boolean;
    repeating: boolean;
    cursor: number;
    stop(): void;
}

export interface SoundOptions {
    volume?: number;
}

export interface ModuleOptions {
    volume?: number;
    repeating?: boolean;
    playing?: boolean;
}

export const Sound: new (path: string, options?: SoundOptions) => SoundLike;
export const Module: new (path: string, options?: ModuleOptions) => ModuleLike;
