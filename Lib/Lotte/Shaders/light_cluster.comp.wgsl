// Cluster light assignment, scatter form: one invocation per light.
//
// This is the GPU half of the clustered light assignment; the CPU reference is
// `Lotte/GFX/LteLightClusters.cpp` and the reasoning is in `docs/graphics/CLUSTERED_LIGHTS.md`.
// The two must agree on four things, which is why they read as the same program:
//
//  1. every one of the eight AABB corners is projected and divided by its `w`;
//  2. a corner at or behind the eye makes the light's range the whole grid (the projection is
//     unbounded there, so a narrower answer would be a guess);
//  3. a range start is floored, a range end is ceiled, and the range is half-open;
//  4. a cluster's count never exceeds the capacity: the excess is counted in `dropped`.
//
// Point 4 costs a compare-exchange instead of a plain `atomicAdd`, because a plain add would
// let `counts` grow past the list and a shader that trusted the count would read past it -
// exactly the bug a ring buffer has.
//
// Slots follow Kaldi's convention: group 3 is the storage-buffer set and the binding is the
// portable slot number the recorder uses.

struct LightBox {
    minimum: vec4<f32>,   // xyz is the low corner; w is padding for std430 alignment
    maximum: vec4<f32>,   // xyz is the high corner; w is padding
};

struct ClusterSettings {
    viewProjection: mat4x4<f32>,
    grid: vec4<u32>,          // x, y, z, maxLightsPerCluster
    lightCount: u32,
    depthZeroToOne: u32,      // 1 for zero-to-one depth (D3D family), 0 for minus-one-to-one
    logarithmicSlices: u32,   // 1 for the log-view-depth distribution, 0 for linear in unit depth
    padding0: u32,
    slicePlanes: vec4<f32>,   // x near plane, y far plane, z/w unused
};

struct ClipBounds {
    minimum: vec3<f32>,
    maximum: vec3<f32>,
    unbounded: u32,
};

@group(3) @binding(0) var<storage, read> lights: array<LightBox>;
@group(3) @binding(1) var<storage, read> settings: ClusterSettings;
@group(3) @binding(2) var<storage, read_write> counts: array<atomic<u32>>;
@group(3) @binding(3) var<storage, read_write> dropped: array<atomic<u32>>;
@group(3) @binding(4) var<storage, read_write> indices: array<u32>;

fn clipToUnit(value: f32) -> f32 {
    return value * 0.5 + 0.5;
}

fn clipDepthToUnit(value: f32) -> f32 {
    if (settings.depthZeroToOne != 0u) {
        return value;
    }
    return clipToUnit(value);
}

// View distance behind a unit clip depth: inverts the perspective depth term
// `u = f (1 - n/z) / (f - n)` the same way the CPU reference's `clusterViewDepth` does.
fn viewDepthFor(unitDepth: f32) -> f32 {
    let near = settings.slicePlanes.x;
    let far = settings.slicePlanes.y;
    let clamped = clamp(unitDepth, 0.0, 1.0);
    let denominator = far - clamped * (far - near);
    if (!(denominator > 1.0e-6)) {
        return far;
    }
    return near * far / denominator;
}

// Depth-slice coordinate, mirroring `Gfx::clusterSliceCoordinate`: linear in unit clip depth, or
// uniform in log view distance (`z * ln(viewDepth / near) / ln(far / near)`) when the grid asked
// for logarithmic slices and its planes are usable.
fn clipDepthToSlice(value: f32) -> f32 {
    let unitDepth = clipDepthToUnit(value);
    let near = settings.slicePlanes.x;
    let far = settings.slicePlanes.y;
    if (settings.logarithmicSlices != 0u && near > 0.0 && far > near) {
        let logRatio = log(far / near);
        if (logRatio > 1.0e-6) {
            let viewDepth = viewDepthFor(unitDepth);
            return f32(settings.grid.z) * log(viewDepth / near) / logRatio;
        }
    }
    return unitDepth * f32(settings.grid.z);
}

fn clampIndex(value: f32, limit: u32) -> u32 {
    if (!(value > 0.0)) {
        return 0u;
    }
    if (value >= f32(limit)) {
        return limit;
    }
    return u32(value);
}

fn projectBounds(light: LightBox) -> ClipBounds {
    var result: ClipBounds;
    result.minimum = vec3<f32>(3.402823e38);
    result.maximum = vec3<f32>(-3.402823e38);
    result.unbounded = 0u;
    for (var corner = 0u; corner < 8u; corner = corner + 1u) {
        let position = vec3<f32>(
            select(light.minimum.x, light.maximum.x, (corner & 1u) != 0u),
            select(light.minimum.y, light.maximum.y, (corner & 2u) != 0u),
            select(light.minimum.z, light.maximum.z, (corner & 4u) != 0u));
        let clip = settings.viewProjection * vec4<f32>(position, 1.0);
        if (clip.w <= 1.0e-6) {
            result.unbounded = 1u;
            return result;
        }
        let ndc = clip.xyz / clip.w;
        result.minimum = min(result.minimum, ndc);
        result.maximum = max(result.maximum, ndc);
    }
    return result;
}

fn reserveSlot(cluster: u32, capacity: u32) -> i32 {
    // Returns the slot to write, or -1 when the cluster is already full. The count is only
    // raised after the slot is claimed, so no invocation ever sees a half-written entry.
    var slot: i32 = -1;
    loop {
        let current = atomicLoad(&counts[cluster]);
        if (current >= capacity) {
            _ = atomicAdd(&dropped[cluster], 1u);
            break;
        }
        let exchanged = atomicCompareExchangeWeak(&counts[cluster], current, current + 1u);
        if (exchanged.exchanged) {
            slot = i32(current);
            break;
        }
    }
    return slot;
}

@compute @workgroup_size(64, 1, 1)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    let lightIndex = id.x;
    if (lightIndex >= settings.lightCount) {
        return;
    }

    let clip = projectBounds(lights[lightIndex]);
    var rangeBegin: vec3<u32>;
    var rangeEnd: vec3<u32>;
    if (clip.unbounded != 0u) {
        rangeBegin = vec3<u32>(0u);
        rangeEnd = settings.grid.xyz;
    } else {
        let xBegin = clipToUnit(clip.minimum.x) * f32(settings.grid.x);
        let xEnd = clipToUnit(clip.maximum.x) * f32(settings.grid.x);
        let yBegin = clipToUnit(clip.minimum.y) * f32(settings.grid.y);
        let yEnd = clipToUnit(clip.maximum.y) * f32(settings.grid.y);
        let zBegin = clipDepthToSlice(clip.minimum.z);
        let zEnd = clipDepthToSlice(clip.maximum.z);
        rangeBegin = vec3<u32>(clampIndex(floor(xBegin), settings.grid.x),
                               clampIndex(floor(yBegin), settings.grid.y),
                               clampIndex(floor(zBegin), settings.grid.z));
        rangeEnd = vec3<u32>(clampIndex(ceil(xEnd), settings.grid.x),
                             clampIndex(ceil(yEnd), settings.grid.y),
                             clampIndex(ceil(zEnd), settings.grid.z));
    }

    if (rangeBegin.x >= rangeEnd.x || rangeBegin.y >= rangeEnd.y || rangeBegin.z >= rangeEnd.z) {
        return;
    }

    let capacity = settings.grid.w;
    for (var z = rangeBegin.z; z < rangeEnd.z; z = z + 1u) {
        for (var y = rangeBegin.y; y < rangeEnd.y; y = y + 1u) {
            for (var x = rangeBegin.x; x < rangeEnd.x; x = x + 1u) {
                // The linearisation the CPU pass uses: X fastest, then Y, then Z.
                let cluster = (z * settings.grid.y + y) * settings.grid.x + x;
                if (capacity == 0u) {
                    _ = atomicAdd(&dropped[cluster], 1u);
                    continue;
                }
                let slot = reserveSlot(cluster, capacity);
                if (slot >= 0) {
                    indices[cluster * capacity + u32(slot)] = lightIndex;
                }
            }
        }
    }
}
