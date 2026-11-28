//! C ABI wrapper around Naga.
//!
//! The header this crate implements is `NagaBridge/include/NagaBridge.h`; the two
//! are edited together, and `NAGA_BRIDGE_ABI_VERSION` is bumped whenever the
//! layout of a structure changes.
//!
//! Three properties are deliberate and are the reason this crate exists instead
//! of calling Naga from C++:
//!
//! - **One stage per call.** Naga's writer takes a `PipelineOptions` that selects
//!   a single entry point, so the bridge validates the whole module and then
//!   emits the requested entry point only. WGSL has no notion of linking two
//!   stages, so Lotte compiles each stage separately.
//! - **Vulkan SPIR-V 1.0, no coordinate flip.** `lang_version` is pinned to
//!   `(1, 0)` and `ADJUST_COORDINATE_SPACE` is *cleared*: Naga's default would
//!   negate the vertex position's `y` to bridge WGSL's y-up NDC and Vulkan's
//!   y-down framebuffer, but Kaldi already does that with
//!   `Gfx::ClipSpaceConventions`, and doing it twice draws the GUI upside down.
//! - **Panics are contained.** Every entry point runs under `catch_unwind`, so a
//!   Naga bug becomes a diagnostic instead of undefined behaviour in C++.

#![allow(clippy::missing_safety_doc)]

use std::ffi::{c_char, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::OnceLock;

use naga::back::spv::{self, PipelineOptions, WriterFlags};
use naga::valid::{Capabilities, ValidationFlags, Validator};
use naga::ShaderStage;

/// Naga revision the bridge is built against; keep in step with
/// `extern/wgpu/Cargo.toml` (`[workspace.package] version`). It is reported by
/// `naga_bridge_version()` for logging only.
const NAGA_VERSION: &str = "30.0.0";

/// ABI revision reported by `naga_bridge_abi_version()`; must match the header.
const ABI_VERSION: u32 = 1;

/// Writer flag: emit debug information (`OpSource`/`OpLine`).
const FLAG_DEBUG_INFO: u32 = 1;

/// Outcome of a call; mirrors `NagaBridgeStatus` in the header.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NagaBridgeStatus {
    Ok = 0,
    InvalidArgument = 1,
    ParseError = 2,
    ValidationError = 3,
    EntryPointError = 4,
    EmitError = 5,
    InternalError = 6,
}

/// Compile arguments; mirrors `NagaBridgeCompileRequest` in the header.
#[repr(C)]
pub struct NagaBridgeCompileRequest {
    pub source: *const c_char,
    pub source_length: usize,
    pub file_name: *const c_char,
    pub entry_point: *const c_char,
    pub language: u32,
    pub stage: u32,
    pub flags: u32,
}

/// Compile outcome; mirrors `NagaBridgeResult` in the header.
#[repr(C)]
pub struct NagaBridgeResult {
    pub status: NagaBridgeStatus,
    pub words: *mut u32,
    pub word_count: usize,
    pub message: *mut c_char,
}

impl NagaBridgeResult {
    /// A successful result that takes ownership of `words`.
    fn success(mut words: Vec<u32>) -> Self {
        words.shrink_to_fit();
        let word_count = words.len();
        let boxed = words.into_boxed_slice();
        Self {
            status: NagaBridgeStatus::Ok,
            words: Box::into_raw(boxed) as *mut u32,
            word_count,
            message: ptr::null_mut(),
        }
    }

    /// A failure result carrying `message`.
    fn failure(status: NagaBridgeStatus, message: impl Into<String>) -> Self {
        let text = message.into().replace('\0', " ");
        let message = CString::new(text).unwrap_or_default();
        Self {
            status,
            words: ptr::null_mut(),
            word_count: 0,
            message: message.into_raw(),
        }
    }
}

/// Human-readable stage name used in diagnostics.
fn stage_name(stage: ShaderStage) -> &'static str {
    match stage {
        ShaderStage::Vertex => "vertex",
        ShaderStage::Fragment => "fragment",
        ShaderStage::Compute => "compute",
        // Ray-tracing stages exist in Naga's enum but not in this ABI.
        _ => "unsupported",
    }
}

/// Maps the header's stage id onto Naga's enum.
fn to_stage(id: u32) -> Result<ShaderStage, (NagaBridgeStatus, String)> {
    match id {
        0 => Ok(ShaderStage::Vertex),
        1 => Ok(ShaderStage::Fragment),
        2 => Ok(ShaderStage::Compute),
        other => Err((
            NagaBridgeStatus::InvalidArgument,
            format!("unknown shader stage id {other} (0 = vertex, 1 = fragment, 2 = compute)"),
        )),
    }
}

/// Reads a NUL-terminated UTF-8 string, or `None` for a null pointer.
///
/// The returned borrow is whatever lifetime the caller names: the pointer's
/// validity is the caller's contract, and the borrow never escapes the compile
/// call.
unsafe fn read_optional_str<'a>(pointer: *const c_char) -> Result<Option<&'a str>, (NagaBridgeStatus, String)> {
    if pointer.is_null() {
        return Ok(None);
    }
    let bytes = unsafe { CStr::from_ptr(pointer) };
    match bytes.to_str() {
        Ok(text) => Ok(Some(text)),
        Err(_) => Err((
            NagaBridgeStatus::InvalidArgument,
            "a string argument is not valid UTF-8".to_string(),
        )),
    }
}

/// Reads the source, honouring an explicit length so it need not be NUL-terminated.
unsafe fn read_source<'a>(pointer: *const c_char, length: usize) -> Result<&'a str, (NagaBridgeStatus, String)> {
    if pointer.is_null() {
        return Err((NagaBridgeStatus::InvalidArgument, "no shader source was supplied".to_string()));
    }
    if length == 0 {
        return read_optional_str(pointer)?
            .ok_or_else(|| (NagaBridgeStatus::InvalidArgument, "empty shader source".to_string()));
    }
    let bytes = unsafe { std::slice::from_raw_parts(pointer as *const u8, length) };
    std::str::from_utf8(bytes).map_err(|_| {
        (
            NagaBridgeStatus::InvalidArgument,
            "the shader source is not valid UTF-8".to_string(),
        )
    })
}

/// Runs Naga's front end for one source.
fn parse_source(
    language: u32,
    stage: ShaderStage,
    source: &str,
) -> Result<naga::Module, (NagaBridgeStatus, String)> {
    match language {
        0 => naga::front::wgsl::parse_str(source)
            .map_err(|error| (NagaBridgeStatus::ParseError, error.emit_to_string(source))),
        1 => {
            let options = naga::front::glsl::Options::from(stage);
            let mut frontend = naga::front::glsl::Frontend::default();
            frontend
                .parse(&options, source)
                .map_err(|error| (NagaBridgeStatus::ParseError, error.emit_to_string(source)))
        }
        other => Err((
            NagaBridgeStatus::InvalidArgument,
            format!("unknown shading language id {other} (0 = WGSL, 1 = GLSL)"),
        )),
    }
}

/// Verifies that `name` exists and implements `stage`.
fn check_entry_point(
    module: &naga::Module,
    name: &str,
    stage: ShaderStage,
) -> Result<(), (NagaBridgeStatus, String)> {
    let mut declared = Vec::new();
    for entry in &module.entry_points {
        if entry.name == name {
            if entry.stage == stage {
                return Ok(());
            }
            return Err((
                NagaBridgeStatus::EntryPointError,
                format!(
                    "entry point `{name}` is a {} entry point, but a {} stage was requested",
                    stage_name(entry.stage),
                    stage_name(stage)
                ),
            ));
        }
        declared.push(format!("`{}` ({})", entry.name, stage_name(entry.stage)));
    }
    Err((
        NagaBridgeStatus::EntryPointError,
        format!(
            "no entry point named `{name}`; the module declares: {}",
            if declared.is_empty() {
                "none".to_string()
            } else {
                declared.join(", ")
            }
        ),
    ))
}


/// The Naga-facing half of `naga_bridge_compile`.
fn compile_impl(request: &NagaBridgeCompileRequest) -> Result<Vec<u32>, (NagaBridgeStatus, String)> {
    let (source, file_name, entry_point) = unsafe {
        (
            read_source(request.source, request.source_length)?,
            read_optional_str(request.file_name)?.unwrap_or("shader"),
            read_optional_str(request.entry_point)?
                .filter(|name| !name.is_empty())
                .unwrap_or("main"),
        )
    };
    let stage = to_stage(request.stage)?;
    let module = parse_source(request.language, stage, source)?;

    let mut validator = Validator::new(ValidationFlags::all(), Capabilities::empty());
    let info = validator.validate(&module).map_err(|error| {
        (
            NagaBridgeStatus::ValidationError,
            error.emit_to_string(source),
        )
    })?;
    check_entry_point(&module, entry_point, stage)?;

    // The writer flags are set explicitly instead of inherited from `Default`:
    //   * `ADJUST_COORDINATE_SPACE` must stay off, see the module documentation;
    //   * `DEBUG` (added by `Default` in debug builds) would make the output
    //     depend on the build profile for no benefit.
    let mut options = spv::Options::default();
    options.lang_version = (1, 0);
    options.flags = WriterFlags::LABEL_VARYINGS | WriterFlags::CLAMP_FRAG_DEPTH;
    // Naga's SPIR-V writer resolves a resource binding through `binding_map`.
    // Fill it from the module's own `@group`/`@binding` attributes, and map them
    // to the *same* numbers: WGSL's group is the Vulkan descriptor set and WGSL's
    // binding is the SPIR-V binding, which is exactly the Kaldi set mapping. The
    // map is the honest alternative to `fake_missing_bindings`, which would
    // invent a value instead of reporting an undeclared binding.
    let mut binding_map = spv::BindingMap::default();
    for (_, global) in module.global_variables.iter() {
        if let Some(binding) = global.binding {
            binding_map.insert(
                binding,
                spv::BindingInfo {
                    descriptor_set: binding.group,
                    binding: binding.binding,
                    binding_array_size: None,
                    external_texture: false,
                },
            );
        }
    }
    options.binding_map = binding_map;
    // A module without explicit `@group`/`@binding` is an authoring error, not a
    // blob to be padded with invented descriptor slots.
    options.fake_missing_bindings = false;
    if request.flags & FLAG_DEBUG_INFO != 0 {
        options.debug_info = Some(spv::DebugInfo {
            source_code: source,
            file_name,
            language: if request.language == 0 {
                spv::SourceLanguage::WGSL
            } else {
                spv::SourceLanguage::GLSL
            },
        });
    }

    let pipeline_options = PipelineOptions {
        shader_stage: stage,
        entry_point: entry_point.to_string(),
    };
    spv::write_vec(&module, &info, &options, Some(&pipeline_options))
        .map_err(|error| (NagaBridgeStatus::EmitError, error.to_string()))
}

/// Turns a panic payload into a diagnostic string.
fn panic_message(payload: &(dyn std::any::Any + Send)) -> String {
    if let Some(text) = payload.downcast_ref::<&str>() {
        return format!("naga-bridge: a Naga panic was caught: {text}");
    }
    if let Some(text) = payload.downcast_ref::<String>() {
        return format!("naga-bridge: a Naga panic was caught: {text}");
    }
    "naga-bridge: a Naga panic was caught (no message)".to_string()
}

/// @copydoc naga_bridge_compile
#[no_mangle]
pub extern "C" fn naga_bridge_compile(request: *const NagaBridgeCompileRequest) -> NagaBridgeResult {
    if request.is_null() {
        return NagaBridgeResult::failure(
            NagaBridgeStatus::InvalidArgument,
            "naga_bridge_compile: the request pointer is null",
        );
    }
    // `request` is borrowed only for the duration of the call. Copying the plain
    // struct keeps the closure free of raw pointers; the strings it points to are
    // read inside `compile_impl`.
    let request = unsafe { ptr::read(request) };
    match catch_unwind(AssertUnwindSafe(|| compile_impl(&request))) {
        Ok(Ok(words)) => NagaBridgeResult::success(words),
        Ok(Err((status, message))) => NagaBridgeResult::failure(status, message),
        Err(payload) => NagaBridgeResult::failure(
            NagaBridgeStatus::InternalError,
            panic_message(payload.as_ref()),
        ),
    }
}

/// @copydoc naga_bridge_free_words
#[no_mangle]
pub extern "C" fn naga_bridge_free_words(words: *mut u32, word_count: usize) {
    if words.is_null() {
        return;
    }
    // The buffer was allocated as `Box<[u32]>` of exactly `word_count` elements.
    let slice = ptr::slice_from_raw_parts_mut(words, word_count);
    drop(unsafe { Box::from_raw(slice) });
}

/// @copydoc naga_bridge_free_string
#[no_mangle]
pub extern "C" fn naga_bridge_free_string(text: *mut c_char) {
    if text.is_null() {
        return;
    }
    drop(unsafe { CString::from_raw(text) });
}

/// @copydoc naga_bridge_abi_version
#[no_mangle]
pub extern "C" fn naga_bridge_abi_version() -> u32 {
    ABI_VERSION
}

/// @copydoc naga_bridge_version
#[no_mangle]
pub extern "C" fn naga_bridge_version() -> *const c_char {
    static VERSION: OnceLock<CString> = OnceLock::new();
    VERSION
        .get_or_init(|| {
            CString::new(format!(
                "naga-bridge {} (Naga {NAGA_VERSION}, ABI {ABI_VERSION})",
                env!("CARGO_PKG_VERSION")
            ))
            .unwrap_or_default()
        })
        .as_ptr()
}

