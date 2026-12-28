// The `CONFIG` module: a read-only snapshot of the ini file, one object per section.

export interface AudioSection {
    readonly fVolumeMaster?: number;
    readonly fVolumeMusic?: number;
    readonly fVolumeEffects?: number;
}

export interface VideoSection {
    readonly uWidth?: number;
    readonly uHeight?: number;
    readonly bFullscreen?: boolean;
}

export interface GameSection {
    readonly fModVolume?: number;
    readonly sSongPath?: string;
    readonly sPlayerName?: string;
    readonly sScene?: string;
}

export interface GraphicsSection {
    readonly sRenderer?: string;
    readonly sBackendLibrary?: string;
    readonly uTextureSize?: number;
    readonly sAntiAliasing?: string;
    readonly bFancyWater?: boolean;
}

export interface Configuration {
    readonly Audio?: AudioSection;
    readonly Video?: VideoSection;
    readonly Game?: GameSection;
    readonly Graphics?: GraphicsSection;
}

export const Audio: AudioSection | undefined;
export const Video: VideoSection | undefined;
export const Game: GameSection | undefined;
export const Graphics: GraphicsSection | undefined;
