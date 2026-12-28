import type { Texture } from './gui';

export interface TextStyle {
    readonly face: string;
    readonly colour: string;
    readonly size: number;
    readonly weight: number;
    readonly italic: boolean;
    readonly underline: boolean;
}

export interface TextStyleOptions {
    element?: string;
    role?: string;
    style?: Partial<TextStyle>;
}

export interface RichTextOptions {
    x?: number;
    y?: number;
    spacing?: number;
    wordSpacing?: number;
    scale?: number;
}

export interface Viewport {
    readonly width: number;
    readonly height: number;
}

export interface BackendInfo {
    readonly fileName: string;
    readonly name: string;
    readonly version: string;
}

/** Decodes and uploads a PNG once; the same path returns the same texture. */
export function loadTexture(path: string): Texture;
export function setRichText(mml: string, options?: RichTextOptions): void;
export function textStyle(options: TextStyleOptions): TextStyle;
/** Selectable scene names, with the Sponza demo first. */
export function scenes(): string[];
/** Starts a scene by name; returns false when it could not be created. */
export function newGame(scene?: string): boolean;
/** Resumes the paused 3D scene; returns false when there is no game to continue. */
export function continueGame(): boolean;
/** Tiles a theme atlas behind the menu; an empty string clears it. */
export function setBackground(alias: string): void;
export function quit(): void;
export function setConfig(section: string, key: string, value: string | number | boolean): void;
export function setFullscreen(value: boolean): void;
/** Dynamically discovers Kaldi renderer backend libraries next to the executable. */
export function kaldiBackends(): BackendInfo[];
/** Dynamically discovers WasmJIT backend plugins and registered backends. */
export function wasmBackends(): BackendInfo[];
export const viewport: Viewport;
