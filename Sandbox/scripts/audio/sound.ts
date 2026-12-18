// The menu's sound state: the one-shot click, the module music and the three volumes.
//
// The values start from the configuration and are written back the moment they
// change, so the ini file the application saves at exit always matches what the player
// hears. A missing sound file is not an error: `valid` is false and `play()` does
// nothing, which is exactly "play it if it exists".

import CONFIG = require('CONFIG');
import Audio = require('Audio');
import System = require('System');

export const volumes = {
    master: CONFIG.Audio?.fVolumeMaster ?? 1,
    music: CONFIG.Audio?.fVolumeMusic ?? CONFIG.Game?.fModVolume ?? 0.1,
    effects: CONFIG.Audio?.fVolumeEffects ?? 1
};

export type VolumeField = keyof typeof volumes;

let clickSound: Audio.SoundLike | null = null;
let music: Audio.ModuleLike | null = null;
let started = false;

/** Pushes the volume state into the music stream and the one-shot player. */
export function applyVolumes(): void {
    if (music !== null) music.volume = volumes.music * volumes.master;
    if (clickSound !== null) clickSound.volume = volumes.effects * volumes.master;
}

/** Stores the volume state in the configuration the application saves on exit. */
export function persistVolumes(): void {
    try {
        System.setConfig('Audio', 'fVolumeMaster', volumes.master);
        System.setConfig('Audio', 'fVolumeMusic', volumes.music);
        System.setConfig('Audio', 'fVolumeEffects', volumes.effects);
    } catch (error) {
        print(`Could not store the volumes: ${error}`);
    }
}

/** Creates the click sound and the music stream, then applies the stored volumes. */
export function initialise(): void {
    if (started) return;
    started = true;

    try {
        const sound = new Audio.Sound('/Cursor1.wav');
        if (sound.valid) {
            clickSound = sound;
            print(`Click sound: ${sound.duration.toFixed(3)} s`);
        } else {
            print('No click sound; enabled widgets stay silent');
        }
    } catch (error) {
        print(`Click sound unavailable: ${error}`);
    }

    print(`Volumes from the configuration: master ${Math.round(volumes.master * 100)}%, ` +
          `music ${Math.round(volumes.music * 100)}%, effects ${Math.round(volumes.effects * 100)}%`);

    const songPath = CONFIG.Game?.sSongPath ?? '/music/Magnus.it';
    try {
        music = new Audio.Module(songPath, {
            volume: volumes.music * volumes.master,
            repeating: true,
            playing: true
        });
    } catch (error) {
        print(`Could not start '${songPath}': ${error}`);
    }

    applyVolumes();
}

/** A disabled entry never reaches its handler, so this is "only enabled widgets click". */
export function playClick(): void {
    if (clickSound !== null) clickSound.play();
}
