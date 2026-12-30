// Cluster light assignment, gather form: one invocation per cluster, zero atomics.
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
// Every invocation tests its single cluster against all active lights (read uniformly across the
// warp from L1 cache) and writes `counts`, `dropped` and `indices` unconditionally - no atomics,
// no workgroup barriers, and no CPU zero-clear uploads required. (Avoids `var<workgroup>` arrays
// because naga 30 emits `ArrayStride` decorations on workgroup arrays, which `spirv-val` rejects
// under Vulkan 1.0.)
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
@group(3) @binding(2) var<storage, read_write> counts: array<u32>;
@group(3) @binding(3) var<storage, read_write> dropped: array<u32>;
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

@compute @workgroup_size(64, 1, 1)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    let cluster = id.x;
    let gridX = settings.grid.x;
    let gridY = settings.grid.y;
    let gridZ = settings.grid.z;
    let totalClusters = gridX * gridY * gridZ;
    if (cluster >= totalClusters) {
        return;
    }

    // The linearisation the CPU pass uses: X fastest, then Y, then Z.
    let xy = gridX * gridY;
    let cz = cluster / xy;
    let rem = cluster - cz * xy;
    let cy = rem / gridX;
    let cx = rem - cy * gridX;

    let capacity = settings.grid.w;
    let listBase = cluster * capacity;
    let lightCount = settings.lightCount;
    var count = 0u;
    var drop = 0u;

    for (var lightIndex = 0u; lightIndex < lightCount; lightIndex = lightIndex + 1u) {
        let clip = projectBounds(lights[lightIndex]);
        var rangeBegin: vec3<u32>;
        var rangeEnd: vec3<u32>;
        if (clip.unbounded != 0u) {
            rangeBegin = vec3<u32>(0u);
            rangeEnd = vec3<u32>(gridX, gridY, gridZ);
        } else {
            let xBegin = clipToUnit(clip.minimum.x) * f32(gridX);
            let xEnd = clipToUnit(clip.maximum.x) * f32(gridX);
            let yBegin = clipToUnit(clip.minimum.y) * f32(gridY);
            let yEnd = clipToUnit(clip.maximum.y) * f32(gridY);
            let zBegin = clipDepthToSlice(clip.minimum.z);
            let zEnd = clipDepthToSlice(clip.maximum.z);
            rangeBegin = vec3<u32>(
                clampIndex(floor(xBegin), gridX),
                clampIndex(floor(yBegin), gridY),
                clampIndex(floor(zBegin), gridZ));
            rangeEnd = vec3<u32>(
                clampIndex(ceil(xEnd), gridX),
                clampIndex(ceil(yEnd), gridY),
                clampIndex(ceil(zEnd), gridZ));
        }

        if (rangeBegin.x < rangeEnd.x && rangeBegin.y < rangeEnd.y && rangeBegin.z < rangeEnd.z
            && cx >= rangeBegin.x && cx < rangeEnd.x
            && cy >= rangeBegin.y && cy < rangeEnd.y
            && cz >= rangeBegin.z && cz < rangeEnd.z) {
            if (count < capacity) {
                indices[listBase + count] = lightIndex;
                count = count + 1u;
            } else {
                drop = drop + 1u;
            }
        }
    }

    counts[cluster] = count;
    dropped[cluster] = drop;
}
