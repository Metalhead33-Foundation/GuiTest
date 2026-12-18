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

declare const System: {
    /** Decodes and uploads a PNG once; the same path returns the same texture. */
    loadTexture(path: string): Texture;
    setRichText(mml: string, options?: RichTextOptions): void;
    textStyle(options: TextStyleOptions): TextStyle;
    /** Selectable scene names, with the Sponza demo first. */
    scenes(): string[];
    /** Starts a scene by name; returns false when it could not be created. */
    newGame(scene?: string): boolean;
    /** Resumes the paused 3D scene; returns false when there is no game to continue. */
    continueGame(): boolean;
    /** Tiles a theme atlas behind the menu; an empty string clears it. */
    setBackground(alias: string): void;
    quit(): void;
    setConfig(section: string, key: string, value: string | number | boolean): void;
    setFullscreen(value: boolean): void;
    readonly viewport: Viewport;
};

export = System;
