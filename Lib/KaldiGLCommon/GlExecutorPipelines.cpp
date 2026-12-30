/**
 * @file GlExecutorPipelines.cpp
 * @brief Pipeline creation, resource binding and draw handlers for the GL executor.
 */
#include "GlCommandExecutor.hpp"
#include "GlExecutorMapping.hpp"
#include "GlProgramCache.hpp"
#include "GlSpirvShader.hpp"
#include <algorithm>
#include <cstdio>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace KALDIGL_NS {

namespace {

/** @brief Releases a GL program and VAO of a pipeline object. */
void releasePipelineObjects(GlPipelineObject& object) noexcept
{
	if (object.vao != 0) {
		glDeleteVertexArrays(1, &object.vao);
		object.vao = 0;
	}
	if (object.program != 0) {
		glDeleteProgram(object.program);
		object.program = 0;
	}
}

/** @brief Deep-copies the attribute part of a vertex descriptor (drops names). */
std::vector<Kld::AttributeDescriptor> copyAttributes(const Kld::VertexDescriptor& descriptor)
{
	std::vector<Kld::AttributeDescriptor> attributes;
	attributes.reserve(descriptor.descriptors.size());
	for (const Kld::AttributeDescriptor& entry : descriptor.descriptors) {
		Kld::AttributeDescriptor attribute = entry;
		attribute.SemanticName = {};
		attributes.push_back(attribute);
	}
	return attributes;
}

/** @brief Reads the shader/program info log into a string. */
std::string shaderInfoLog(GLuint shader)
{
	GLint length = 0;
	glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
	if (length <= 0) {
		return {};
	}
	std::vector<char> text(static_cast<std::size_t>(length));
	glGetShaderInfoLog(shader, length, nullptr, text.data());
	return std::string(text.data());
}

/** @brief Reads the program info log into a string. */
std::string programInfoLog(GLuint program)
{
	GLint length = 0;
	glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
	if (length <= 0) {
		return {};
	}
	std::vector<char> text(static_cast<std::size_t>(length));
	glGetProgramInfoLog(program, length, nullptr, text.data());
	return std::string(text.data());
}

/**
 * @brief Reports whether the driver exposes a program-binary entry point pair.
 * @return True when both retrieval and installation are available.
 */
bool canMoveProgramBinaries() noexcept
{
#if KALDIGL_IS_GLES
	// The ES extension is preferred; glad aliases it to the ES 3.0 core entry points
	// when the driver only has those, so a null here means neither exists.
	return glad_glGetProgramBinaryOES != nullptr && glad_glProgramBinaryOES != nullptr;
#else
	return glad_glGetProgramBinary != nullptr && glad_glProgramBinary != nullptr;
#endif
}

/** @brief Installs a driver program blob into @p program. */
void installProgramBinary(GLuint program, std::uint32_t binaryFormat,
						  std::span<const std::uint8_t> bytes) noexcept
{
#if KALDIGL_IS_GLES
	glProgramBinaryOES(program, static_cast<GLenum>(binaryFormat), bytes.data(),
					   static_cast<GLint>(bytes.size()));
#else
	glProgramBinary(program, static_cast<GLenum>(binaryFormat), bytes.data(),
					static_cast<GLsizei>(bytes.size()));
#endif
}

/**
 * @brief Reads the driver's compiled program back.
 * @return True when the driver produced a non-empty blob.
 */
bool fetchProgramBinary(GLuint program, std::uint32_t& binaryFormat,
						std::vector<std::uint8_t>& bytes)
{
	GLint length = 0;
#if KALDIGL_IS_GLES
	glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH_OES, &length);
#else
	glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
#endif
	if (length <= 0) {
		return false;
	}
	bytes.resize(static_cast<std::size_t>(length));
	GLsizei written = 0;
	GLenum format = 0;
#if KALDIGL_IS_GLES
	glGetProgramBinaryOES(program, length, &written, &format, bytes.data());
#else
	glGetProgramBinary(program, length, &written, &format, bytes.data());
#endif
	if (written <= 0) {
		bytes.clear();
		return false;
	}
	bytes.resize(static_cast<std::size_t>(written));
	binaryFormat = format;
	return true;
}

} // namespace

Kld::HalStatus CommandExecutor::linkProgram(const Kld::ShaderBinaryDescriptor* binaries,
					    std::uint32_t count, GLuint& program,
					    const Kld::OpCreatePipeline* pipeline,
					    GlPipelineObject* object)
{
	if (binaries == nullptr || count == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a pipeline needs at least one shader binary");
	}
	// The merged-sampler map is a property of the SPIR-V modules, not of the compiled GLSL, so
	// collect it even when the driver program binary comes from the shader cache.
	if (object != nullptr) {
		object->samplerUnits.clear();
		for (std::uint32_t index = 0; index < count; ++index) {
			const Kld::ShaderBinaryDescriptor& binary = binaries[index];
			if (binary.spirv == nullptr || binary.wordCount == 0) {
				continue;
			}
			try {
				for (const GlSamplerUnit& unit : spirvSamplerUnits(binary)) {
					object->samplerUnits.emplace_back(unit.samplerBinding, unit.textureUnit);
				}
			} catch (const std::exception& error) {
				return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
			}
		}
		std::sort(object->samplerUnits.begin(), object->samplerUnits.end());
		object->samplerUnits.erase(
			std::unique(object->samplerUnits.begin(), object->samplerUnits.end()),
			object->samplerUnits.end());
		// The same reflection answers whether a module uses the sample variables: desktop GL needs
		// `GL_SAMPLE_SHADING` on for `gl_SampleID`/`gl_SampleMask` to mean anything, and
		// `bindPipeline` toggles it from this flag.
		object->usesSampleVariables = false;
		for (std::uint32_t index = 0; index < count; ++index) {
			const Kld::ShaderBinaryDescriptor& binary = binaries[index];
			if (binary.stage == Kld::ShaderStage::Fragment
				&& spirvUsesSampleVariables(binary)) {
				object->usesSampleVariables = true;
			}
		}
	}
	// The driver's own compiled program is the only artefact that also removes the
	// driver's work, so when the host attached a store it is tried first. Every
	// failure below falls through to the normal compile path, because a cache must
	// never be able to break pipeline creation.
	const GlProgramKey cacheKey = canMoveProgramBinaries()
			? ProgramCache::keyFor(binaries, count) : GlProgramKey {};
	if (!cacheKey.empty()) {
		std::uint32_t binaryFormat = 0;
		std::vector<std::uint8_t> blob;
		if (ProgramCache::load(cacheKey, binaryFormat, blob)) {
			program = glCreateProgram();
			if (program == 0) {
				return fail(Kld::HalStatusCode::AllocationFailed,
					    "glCreateProgram returned no name");
			}
			installProgramBinary(program, binaryFormat, blob);
			GLint restored = 0;
			glGetProgramiv(program, GL_LINK_STATUS, &restored);
			if (restored == GL_TRUE) {
				ProgramCache::report("linked program served from the cache");
				return Kld::HalOk;
			}
			// A blob from another driver, or a stale one: drop it and compile.
			glDeleteProgram(program);
			program = 0;
			ProgramCache::report("cached program binary rejected; compiling");
		}
	}
	program = glCreateProgram();
	if (program == 0) {
		return fail(Kld::HalStatusCode::AllocationFailed, "glCreateProgram returned no name");
	}
	std::vector<GLuint> shaders;
	const auto cleanup = [&] {
		for (const GLuint shader : shaders) {
			glDetachShader(program, shader);
			glDeleteShader(shader);
		}
		glDeleteProgram(program);
		program = 0;
	};
	for (std::uint32_t index = 0; index < count; ++index) {
		const Kld::ShaderBinaryDescriptor& binary = binaries[index];
		if (binary.spirv == nullptr || binary.wordCount == 0) {
			cleanup();
			return fail(Kld::HalStatusCode::InvalidCommand, "a shader binary has no SPIR-V words");
		}
		std::string source;
		try {
			source = spirvToGlsl(binary);
		} catch (const std::exception& error) {
			cleanup();
			return fail(Kld::HalStatusCode::ShaderCreationFailed, error.what());
		}
		const GLenum stage = detail::shaderStage(binary.stage);
		if (stage == 0) {
			// The dialect has no such stage (mesh/amplification on OpenGL ES). Refusing here
			// rather than creating a vertex shader from mesh-shader SPIR-V is the difference
			// between an honest answer and a pipeline that links into nonsense.
			cleanup();
			return failUnsupported("this GL dialect has no shader stage for the requested "
					       "SPIR-V module");
		}
		const GLuint shader = glCreateShader(stage);
		const char* text = source.c_str();
		glShaderSource(shader, 1, &text, nullptr);
		glCompileShader(shader);
		GLint compiled = 0;
		glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
		if (compiled == GL_FALSE) {
			const std::string log = shaderInfoLog(shader);
			glDeleteShader(shader);
			cleanup();
			return fail(Kld::HalStatusCode::ShaderCreationFailed,
				    log.empty() ? "glCompileShader failed" : log);
		}
		glAttachShader(program, shader);
		shaders.push_back(shader);
	}
	if (!cacheKey.empty()) {
		// Without the hint a driver may link in a way it cannot hand back.
		glProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
	}
	if (pipeline != nullptr && pipeline->streamOutputVaryingCount > 0) {
		// A transform-feedback capture is *program* state in OpenGL: the varying list has to be
		// declared before the link, which is why the pipeline's declaration is passed in here.
		if (pipeline->streamOutputVaryings == nullptr) {
			cleanup();
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "a stream-output pipeline needs its varying list");
		}
		std::vector<const char*> names;
		names.reserve(pipeline->streamOutputVaryingCount);
		for (std::uint32_t varying = 0; varying < pipeline->streamOutputVaryingCount; ++varying) {
			const Kld::StreamOutputVarying& source = pipeline->streamOutputVaryings[varying];
			if (source.semantic == nullptr) {
				cleanup();
				return fail(Kld::HalStatusCode::InvalidCommand,
					    "a stream-output varying has no semantic name");
			}
			// OpenGL captures whole varyings: a partial range is the caller's to narrow.
			names.push_back(source.semantic);
		}
		glTransformFeedbackVaryings(program, static_cast<GLsizei>(names.size()), names.data(),
					    GL_INTERLEAVED_ATTRIBS);
	}
	glLinkProgram(program);
	GLint linked = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	if (linked == GL_FALSE) {
		const std::string log = programInfoLog(program);
		cleanup();
		return fail(Kld::HalStatusCode::PipelineCreationFailed,
			    log.empty() ? "glLinkProgram failed" : log);
	}
	for (const GLuint shader : shaders) {
		glDetachShader(program, shader);
		glDeleteShader(shader);
	}
	if (!cacheKey.empty()) {
		std::uint32_t binaryFormat = 0;
		std::vector<std::uint8_t> blob;
		if (fetchProgramBinary(program, binaryFormat, blob)
				&& ProgramCache::store(cacheKey, binaryFormat, blob)) {
			std::string message = "stored linked program (";
			message.append(std::to_string(blob.size()));
			message.append(" bytes) as ");
			message.append(cacheKey.toString());
			ProgramCache::report(message.c_str());
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::makeVertexArray(GlPipelineObject& object,
						const Kld::VertexDescriptor* descriptor)
{
	if (descriptor == nullptr || descriptor->descriptors.empty()) {
		return Kld::HalOk; // A pipeline without vertex input (fullscreen pass, compute-like).
	}
	object.stride = descriptor->stride;
	object.instanceStride = descriptor->instanceStride;
	object.attributes = copyAttributes(*descriptor);
	glGenVertexArrays(1, &object.vao);
	if (object.vao == 0) {
		return fail(Kld::HalStatusCode::AllocationFailed, "glGenVertexArrays returned no name");
	}
	glBindVertexArray(object.vao);
	Kld::VertexDescriptor applied {};
	applied.stride = object.stride;
	applied.descriptors = std::span<const Kld::AttributeDescriptor>(object.attributes.data(),
							 object.attributes.size());
	applied.instanceStride = object.instanceStride;
	const bool complete = applyVertexDescriptor(applied, 0);
	glBindVertexArray(currentVertexArray_ != 0 ? currentVertexArray_ : defaultVertexArray_);
	if (!complete) {
		releasePipelineObjects(object);
		return failUnsupported("the vertex descriptor uses an attribute format this dialect cannot express");
	}
	object.hasVertexInput = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::buildGraphicsPipeline(GlPipelineObject& object,
						      const Kld::OpCreatePipeline& op)
{
	if (op.shaderBinaries == nullptr || op.shaderBinaryCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a graphics pipeline needs at least one shader binary");
	}
	Kld::HalStatus status = linkProgram(op.shaderBinaries, op.shaderBinaryCount, object.program,
					    &op, &object);
	if (!status.ok()) {
		return status;
	}
	status = makeVertexArray(object, op.vertexInput);
	if (!status.ok()) {
		releasePipelineObjects(object);
		return status;
	}
	// The GLSL emitted by GlSpirvShader carries explicit layout(binding = N)
	// decorations, so the binding layout is advisory here - but a layout that
	// cannot fit the probed limits is still worth rejecting early.
	const Kld::PipelineBindingLayout* layout = op.bindingLayout;
	const auto exceeds = [](std::uint32_t slot, std::uint32_t count, std::uint32_t limit) {
		// Zero is the HAL's "unbounded" and OpenGL expresses it for free: a GLSL binding is a
		// name, not a descriptor-table index, so there is no fixed array to overrun. Every other
		// backend has to reject it, which is why the field exists at all.
		return count != 0 && limit != 0 && slot + count > limit;
	};
	if (layout != nullptr) {
		for (std::uint32_t index = 0; index < layout->sampledTextureCount; ++index) {
			const Kld::SampledTextureBindingLayout& entry = layout->sampledTextures[index];
			if (exceeds(entry.slot, entry.count, capabilities_.maxSampledTextureBindings)) {
				releasePipelineObjects(object);
				return failUnsupported("the pipeline's sampled texture layout exceeds the limit");
			}
		}
		for (std::uint32_t index = 0; index < layout->samplerCount; ++index) {
			const Kld::SamplerBindingLayout& entry = layout->samplers[index];
			if (exceeds(entry.slot, entry.count, capabilities_.maxSamplerBindings)) {
				releasePipelineObjects(object);
				return failUnsupported("the pipeline's sampler layout exceeds the limit");
			}
		}
		for (std::uint32_t index = 0; index < layout->uniformBufferCount; ++index) {
			const Kld::UniformBufferBindingLayout& entry = layout->uniformBuffers[index];
			if (exceeds(entry.slot, 1, capabilities_.maxUniformBufferBindings)) {
				releasePipelineObjects(object);
				return failUnsupported("the pipeline's uniform buffer layout exceeds the limit");
			}
		}
		for (std::uint32_t index = 0; index < layout->storageBufferCount; ++index) {
			const Kld::StorageBufferBindingLayout& entry = layout->storageBuffers[index];
			if (exceeds(entry.slot, 1, capabilities_.maxStorageBufferBindings)) {
				releasePipelineObjects(object);
				return failUnsupported("the pipeline's storage buffer layout exceeds the limit");
			}
		}
		for (std::uint32_t index = 0; index < layout->storageImageCount; ++index) {
			const Kld::StorageImageBindingLayout& entry = layout->storageImages[index];
			if (exceeds(entry.slot, entry.count, capabilities_.maxStorageImageBindings)) {
				releasePipelineObjects(object);
				return failUnsupported("the pipeline's storage image layout exceeds the limit");
			}
		}
	}
	if (op.patchControlPoints > 32) {
		releasePipelineObjects(object);
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a patch has at most 32 control points");
	}
	object.patchControlPoints = op.patchControlPoints;
	object.name = op.name != nullptr ? op.name : "";
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::buildComputePipeline(GlPipelineObject& object,
						     const Kld::OpCreateComputePipeline& op)
{
	if (op.shader == nullptr || op.shader->spirv == nullptr || op.shader->wordCount == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a compute pipeline needs a SPIR-V shader");
	}
	const Kld::HalStatus status = linkProgram(op.shader, 1, object.program, nullptr, &object);
	if (!status.ok()) {
		return status;
	}
	object.name = op.name != nullptr ? op.name : "";
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createPipeline(const Kld::OpCreatePipeline& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "pipeline handle is zero or already in use");
	}
	GlPipelineObject object;
	const Kld::HalStatus status = buildGraphicsPipeline(object, op);
	if (!status.ok()) {
		return status;
	}
	// Fixed-function state the pipeline carries (`OpCreatePipeline::state`): `bindPipeline`
	// re-applies it through the same three handlers the dynamic ops use. Validation happens on
	// the first bind, where a backend that cannot express the state reports it.
	if (op.state != nullptr) {
		object.fixedState = *op.state;
		object.hasFixedState = true;
	}
	if (debugLabelsEnabled_ && glObjectLabel != nullptr && !object.name.empty()) {
		glObjectLabel(GL_PROGRAM, object.program, -1, object.name.c_str());
	}
	pipelines_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createComputePipeline(const Kld::OpCreateComputePipeline& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "pipeline handle is zero or already in use");
	}
	GlPipelineObject object;
	const Kld::HalStatus status = buildComputePipeline(object, op);
	if (!status.ok()) {
		return status;
	}
	if (debugLabelsEnabled_ && glObjectLabel != nullptr && !object.name.empty()) {
		glObjectLabel(GL_PROGRAM, object.program, -1, object.name.c_str());
	}
	computePipelines_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyPipeline(const Kld::OpDestroyPipeline& op)
{
	const auto found = pipelines_.find(op.id);
	if (found == pipelines_.end()) {
		return failInvalidHandle("pipeline", op.id);
	}
	if (boundPipeline_ == op.id) {
		glUseProgram(0);
		glBindVertexArray(defaultVertexArray_);
		boundPipeline_ = 0;
		currentProgram_ = 0;
		currentVertexArray_ = defaultVertexArray_;
		boundIndexBufferVao_ = 0;
		boundIndexBufferName_ = 0;
	}
	releasePipelineObjects(found->second);
	pipelines_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyComputePipeline(const Kld::OpDestroyComputePipeline& op)
{
	const auto found = computePipelines_.find(op.id);
	if (found == computePipelines_.end()) {
		return failInvalidHandle("compute pipeline", op.id);
	}
	if (currentProgram_ == found->second.program) {
		glUseProgram(0);
		currentProgram_ = 0;
		boundComputePipeline_ = 0;
		computePipelineActive_ = false;
	}
	releasePipelineObjects(found->second);
	computePipelines_.erase(found);
	return Kld::HalOk;
}

void CommandExecutor::reapplyVertexState()
{
	const std::size_t limit = std::min(activeVertexBindingCount_, vertexBindings_.size());
	for (std::size_t binding = 0; binding < limit; ++binding) {
		const VertexBindingState& state = vertexBindings_[binding];
		if (!state.valid) {
			continue;
		}
		GlBufferObject* object = buffer(state.buffer);
		if (object == nullptr) {
			continue;
		}
		glBindVertexBuffer(static_cast<GLuint>(binding), object->name, state.offset, state.stride);
		if (glVertexBindingDivisor != nullptr && state.divisor != 0u) {
			glVertexBindingDivisor(static_cast<GLuint>(binding), state.divisor);
		}
	}
	if (indexBinding_.valid) {
		GlBufferObject* object = buffer(indexBinding_.buffer);
		const GLuint name = object != nullptr ? object->name : 0;
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, name);
		boundIndexBufferVao_ = currentVertexArray_;
		boundIndexBufferName_ = name;
	}
}

Kld::HalStatus CommandExecutor::bindPipeline(const Kld::OpBindPipeline& op)
{
	GlPipelineObject* object = pipeline(op.id);
	if (object == nullptr) {
		return failInvalidHandle("pipeline", op.id);
	}
	const bool samePipeline =
		(op.id == boundPipeline_ && !computePipelineActive_ && currentProgram_ == object->program);
	if (!samePipeline) {
		glUseProgram(object->program);
		glBindVertexArray(object->vao != 0 ? object->vao : defaultVertexArray_);
		currentProgram_ = object->program;
		currentVertexArray_ = object->vao != 0 ? object->vao : defaultVertexArray_;
		boundPipeline_ = op.id;
		boundComputePipeline_ = 0;
		computePipelineActive_ = false;
	}
	// A pipeline created with fixed state (`OpCreatePipeline::state`) applies it here, exactly as
	// the three `OpSet*State` handlers would - "as if recorded right before the bind". A later
	// state op still overrides the matching part.
	if (object->hasFixedState) {
		const Kld::GraphicsPipelineState& fixed = object->fixedState;
		if (const Kld::HalStatus state = setBlendState(fixed.blend); !state.ok()) {
			return state;
		}
		if (const Kld::HalStatus state = setDepthStencilState(fixed.depthStencil); !state.ok()) {
			return state;
		}
		if (const Kld::HalStatus state = setRasterizerState(fixed.rasterizer); !state.ok()) {
			return state;
		}
	}
	if (!samePipeline) {
		// Vertex and index buffer bindings are VAO state, so a pipeline switch has to
		// reapply what the stream recorded.
		reapplyVertexState();
		// The patch size is context state here, unlike Vulkan where it is baked into the pipeline
		// object, so binding a tessellating pipeline is what sets it.
		if (object->patchControlPoints != 0) {
			glPatchParameteri(GL_PATCH_VERTICES, static_cast<GLint>(object->patchControlPoints));
		}
	}
#if !KALDIGL_IS_GLES
	// Desktop GL runs a fragment shader once per sample only while `GL_SAMPLE_SHADING` is on at a
	// minimum rate of 1.0; a program that reads `gl_SampleID` or writes `gl_SampleMask` (the
	// stochastic coverage probe, `coverage_probe.frag`) would otherwise write undefined values.
	// GLES 3.2 has no such state - the builtins imply per-sample execution - so this is desktop
	// only, and it is turned on only while such a pipeline is bound.
	if (object->usesSampleVariables != sampleShadingEnabled_) {
		if (object->usesSampleVariables) {
			glEnable(GL_SAMPLE_SHADING);
			glMinSampleShading(1.0f);
		} else {
			glDisable(GL_SAMPLE_SHADING);
		}
		sampleShadingEnabled_ = object->usesSampleVariables;
	}
#endif
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindComputePipeline(const Kld::OpBindComputePipeline& op)
{
	GlPipelineObject* object = computePipeline(op.id);
	if (object == nullptr) {
		return failInvalidHandle("compute pipeline", op.id);
	}
	if (op.id == boundComputePipeline_ && computePipelineActive_
	    && currentProgram_ == object->program) {
		return Kld::HalOk;
	}
	glUseProgram(object->program);
	currentProgram_ = object->program;
	boundPipeline_ = 0;
	boundComputePipeline_ = op.id;
	computePipelineActive_ = true;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindTexture(const Kld::OpBindTexture& op)
{
	if (maxTextureUnits_ > 0 && op.slot >= static_cast<std::uint32_t>(maxTextureUnits_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture unit exceeds the probed limit");
	}
	GlTextureObject* object = texture(op.texture);
	if (object == nullptr) {
		// A render target's colour output is an *image*, not a texture, and a post pass has to
		// sample it. GL draws no line between the two - both are texture objects - so the lookup
		// falls through to the image table instead of failing an otherwise valid binding.
		object = image(op.texture);
	}
	if (object == nullptr) {
		return failInvalidHandle("texture", op.texture);
	}
	const GLenum target = detail::textureTarget(op.type);
	if (target == 0) {
		return failUnsupported("OpenGL ES has no 1D texture targets");
	}
	if (object->target != target) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the bound texture's target does not match the declared binding type");
	}
	if (op.slot < boundTextures_.size() && boundTextures_[op.slot].target == target
	    && boundTextures_[op.slot].name == object->name) {
		return Kld::HalOk;
	}
	activateTextureUnit(op.slot);
	glBindTexture(target, object->name);
	if (op.slot < boundTextures_.size()) {
		boundTextures_[op.slot] = CachedTextureBinding { target, object->name };
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindSampler(const Kld::OpBindSampler& op)
{
	if (capabilities_.maxSamplerBindings != 0 && op.slot >= capabilities_.maxSamplerBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "sampler slot exceeds the probed limit");
	}
	GlSamplerObject* object = sampler(op.sampler);
	if (object == nullptr) {
		return failInvalidHandle("sampler", op.sampler);
	}
	const GlPipelineObject* bound = nullptr;
	if (computePipelineActive_) {
		if (boundComputePipeline_ != 0) {
			bound = computePipeline(boundComputePipeline_);
		}
	} else if (boundPipeline_ != 0) {
		bound = pipeline(boundPipeline_);
	}
	if (bound == nullptr) {
		// No program is bound yet: preserve the explicit texture-unit binding.
		if (op.slot >= boundSamplers_.size() || boundSamplers_[op.slot] != object->name) {
			glBindSampler(op.slot, object->name);
			if (op.slot < boundSamplers_.size()) {
				boundSamplers_[op.slot] = object->name;
			}
		}
		return Kld::HalOk;
	}
	// GL addresses samplers by texture unit, not by the SPIR-V set-1 sampler binding. Apply
	// the sampler to every unit whose merged combined sampler uses this binding.
	for (const auto& [samplerBinding, textureUnit] : bound->samplerUnits) {
		if (samplerBinding == op.slot) {
			if (textureUnit >= boundSamplers_.size() || boundSamplers_[textureUnit] != object->name) {
				glBindSampler(textureUnit, object->name);
				if (textureUnit < boundSamplers_.size()) {
					boundSamplers_[textureUnit] = object->name;
				}
			}
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindUniformBuffer(const Kld::OpBindUniformBuffer& op)
{
	if (capabilities_.maxUniformBufferBindings != 0
	    && op.slot >= capabilities_.maxUniformBufferBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "uniform buffer slot exceeds the probed limit");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	const std::uint32_t size = op.size != 0 ? op.size : object->size - std::min(op.offset, object->size);
	if (op.offset > object->size || size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the uniform range is outside the buffer");
	}
	const auto offset = static_cast<GLintptr>(op.offset);
	const auto rangeSize = static_cast<GLsizeiptr>(size);
	if (op.slot < boundUbos_.size() && boundUbos_[op.slot].name == object->name
	    && boundUbos_[op.slot].offset == offset && boundUbos_[op.slot].size == rangeSize) {
		return Kld::HalOk;
	}
	glBindBufferRange(GL_UNIFORM_BUFFER, op.slot, object->name, offset, rangeSize);
	if (op.slot < boundUbos_.size()) {
		boundUbos_[op.slot] = CachedBufferRange { object->name, offset, rangeSize };
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindStorageBuffer(const Kld::OpBindStorageBuffer& op)
{
	if (capabilities_.maxStorageBufferBindings != 0
	    && op.slot >= capabilities_.maxStorageBufferBindings) {
		return fail(Kld::HalStatusCode::InvalidCommand, "storage buffer slot exceeds the probed limit");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	const std::uint32_t size = op.size != 0 ? op.size : object->size - std::min(op.offset, object->size);
	if (op.offset > object->size || size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the storage range is outside the buffer");
	}
	const auto offset = static_cast<GLintptr>(op.offset);
	const auto rangeSize = static_cast<GLsizeiptr>(size);
	if (op.slot < boundSsbos_.size() && boundSsbos_[op.slot].name == object->name
	    && boundSsbos_[op.slot].offset == offset && boundSsbos_[op.slot].size == rangeSize) {
		return Kld::HalOk;
	}
	glBindBufferRange(GL_SHADER_STORAGE_BUFFER, op.slot, object->name, offset, rangeSize);
	if (op.slot < boundSsbos_.size()) {
		boundSsbos_[op.slot] = CachedBufferRange { object->name, offset, rangeSize };
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindStorageImage(const Kld::OpBindStorageImage& op)
{
	if (maxImageUnits_ > 0 && op.slot >= static_cast<std::uint32_t>(maxImageUnits_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image unit exceeds the probed limit");
	}
	GlTextureObject* object = image(op.image);
	if (object == nullptr) {
		// An array texture is a texture, not an image: a compute kernel writes it through its
		// storage usage, so the lookup falls through to the texture table.
		object = texture(op.image);
	}
	if (object == nullptr) {
		return failInvalidHandle("image", op.image);
	}
	if (object->multisampled) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a multisampled image cannot be bound as a storage image");
	}
	// `layered` binds every layer as one `image2DArray`; the slice form binds layer `op.layer` as
	// an `image2D`, which is what GL's `glBindImageTexture` layer argument does. A 3D texture has
	// no array layers: the whole volume must use `GL_TRUE` (passing `GL_FALSE` leaves only one z
	// slice writable on GL drivers).
	const bool layered = op.layered || object->target == GL_TEXTURE_3D;
	glBindImageTexture(op.slot, object->name, op.mipLevel, layered ? GL_TRUE : GL_FALSE,
			   layered ? 0u : op.layer, detail::storageAccess(op.access),
			   object->internalFormat);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindVertexBuffer(const Kld::OpBindVertexBuffer& op)
{
	if (op.binding >= vertexBindings_.size()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "vertex buffer binding index is out of range");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	VertexBindingState& state = vertexBindings_[op.binding];
	if (currentVertexArray_ != 0 && state.valid && state.buffer == op.buffer
	    && state.offset == op.offset && state.stride == op.stride
	    && state.divisor == op.instanceDivisor) {
		return Kld::HalOk;
	}
	const std::uint32_t previousDivisor = state.divisor;
	state.buffer = op.buffer;
	state.offset = op.offset;
	state.stride = op.stride;
	state.divisor = op.instanceDivisor;
	state.valid = true;
	if (static_cast<std::size_t>(op.binding) + 1u > activeVertexBindingCount_) {
		activeVertexBindingCount_ = static_cast<std::size_t>(op.binding) + 1u;
	}
	if (currentVertexArray_ != 0) {
		glBindVertexBuffer(op.binding, object->name, op.offset, op.stride);
		if (glVertexBindingDivisor != nullptr
			&& (op.instanceDivisor != 0u || previousDivisor != 0u)) {
			glVertexBindingDivisor(op.binding, op.instanceDivisor);
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindIndexBuffer(const Kld::OpBindIndexBuffer& op)
{
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	indexBinding_.buffer = op.buffer;
	indexBinding_.offset = op.offset;
	indexBinding_.type = op.type;
	indexBinding_.valid = true;
	if (currentVertexArray_ != 0
	    && (boundIndexBufferVao_ != currentVertexArray_ || boundIndexBufferName_ != object->name)) {
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, object->name);
		boundIndexBufferVao_ = currentVertexArray_;
		boundIndexBufferName_ = object->name;
	}
	return Kld::HalOk;
}

namespace {

/** @brief Applies a Kaldi line thickness; GL/GLES may clamp it to 1.0. */
void applyLineWidth(float thickness) noexcept
{
	if (thickness > 0.0f) {
		glLineWidth(thickness);
	}
}

/** @brief True when a graphics draw can execute with the tracked state. */
bool graphicsPipelineBound(GLuint program, bool computePipelineActive) noexcept
{
	return program != 0 && !computePipelineActive;
}

} // namespace

Kld::HalStatus CommandExecutor::drawArrays(GLenum mode, std::uint32_t first, std::uint32_t count,
					   std::uint32_t instances, std::uint32_t baseInstance)
{
	if (!graphicsPipelineBound(currentProgram_, computePipelineActive_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (count == 0 || instances == 0) {
		return Kld::HalOk;
	}
	pendingBarrierMask_ = 0;
#if KALDIGL_IS_GLES
	if (baseInstance != 0) {
		return failUnsupported("OpenGL ES has no base-instance draws");
	}
	if (instances == 1) {
		glDrawArrays(mode, static_cast<GLint>(first), static_cast<GLsizei>(count));
	} else {
		glDrawArraysInstanced(mode, static_cast<GLint>(first), static_cast<GLsizei>(count),
				      static_cast<GLsizei>(instances));
	}
#else
	if (instances == 1 && baseInstance == 0) {
		glDrawArrays(mode, static_cast<GLint>(first), static_cast<GLsizei>(count));
	} else if (baseInstance == 0) {
		glDrawArraysInstanced(mode, static_cast<GLint>(first), static_cast<GLsizei>(count),
				      static_cast<GLsizei>(instances));
	} else {
		glDrawArraysInstancedBaseInstance(mode, static_cast<GLint>(first),
						  static_cast<GLsizei>(count),
						  static_cast<GLsizei>(instances), baseInstance);
	}
#endif
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawElements(GLenum mode, std::uint32_t indexCount,
					     std::uint32_t byteOffset, std::uint32_t baseVertex,
					     std::uint32_t instances, std::uint32_t baseInstance)
{
	if (!graphicsPipelineBound(currentProgram_, computePipelineActive_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	if (!indexBinding_.valid) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed draw needs a bound index buffer");
	}
	if (indexCount == 0 || instances == 0) {
		return Kld::HalOk;
	}
	pendingBarrierMask_ = 0;
	const GLenum type = detail::indexType(indexBinding_.type);
	const auto offset = reinterpret_cast<const void*>(
		static_cast<std::uintptr_t>(indexBinding_.offset) + byteOffset);
#if KALDIGL_IS_GLES
	if (baseInstance != 0) {
		return failUnsupported("OpenGL ES has no base-instance draws");
	}
	if (instances == 1) {
		glDrawElementsBaseVertex(mode, static_cast<GLsizei>(indexCount), type, offset,
					 static_cast<GLint>(baseVertex));
	} else {
		glDrawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(indexCount), type, offset,
						  static_cast<GLsizei>(instances),
						  static_cast<GLint>(baseVertex));
	}
#else
	if (instances == 1 && baseInstance == 0) {
		glDrawElementsBaseVertex(mode, static_cast<GLsizei>(indexCount), type, offset,
					 static_cast<GLint>(baseVertex));
	} else if (baseInstance == 0) {
		glDrawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(indexCount), type, offset,
						  static_cast<GLsizei>(instances),
						  static_cast<GLint>(baseVertex));
	} else {
		glDrawElementsInstancedBaseVertexBaseInstance(
			mode, static_cast<GLsizei>(indexCount), type, offset,
			static_cast<GLsizei>(instances), static_cast<GLint>(baseVertex), baseInstance);
	}
#endif
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawTriangles(const Kld::OpDrawTriangles& op)
{
	return drawArrays(GL_TRIANGLES, op.vertexOffset, op.vertexCount, 1, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedTriangles(const Kld::OpDrawIndexedTriangles& op)
{
	return drawElements(GL_TRIANGLES, op.indexCount, op.indexOffset, op.vertexOffset, 1, 0);
}

Kld::HalStatus CommandExecutor::drawLines(const Kld::OpDrawLines& op)
{
	applyLineWidth(op.thickness);
	return drawArrays(GL_LINES, op.vertexOffset, op.vertexCount, 1, 0);
}

Kld::HalStatus CommandExecutor::drawIndexedLines(const Kld::OpDrawIndexedLines& op)
{
	applyLineWidth(op.thickness);
	return drawElements(GL_LINES, op.indexCount, op.indexOffset, op.vertexOffset, 1, 0);
}

Kld::HalStatus CommandExecutor::drawTrianglesInstanced(const Kld::OpDrawTrianglesInstanced& op)
{
	return drawArrays(GL_TRIANGLES, op.vertexOffset, op.vertexCount, op.instanceCount,
			  op.firstInstance);
}

Kld::HalStatus CommandExecutor::drawIndexedTrianglesInstanced(
	const Kld::OpDrawIndexedTrianglesInstanced& op)
{
	return drawElements(GL_TRIANGLES, op.indexCount, op.indexOffset, op.vertexOffset,
			    op.instanceCount, op.firstInstance);
}

Kld::HalStatus CommandExecutor::drawLinesInstanced(const Kld::OpDrawLinesInstanced& op)
{
	applyLineWidth(op.thickness);
	return drawArrays(GL_LINES, op.vertexOffset, op.vertexCount, op.instanceCount, op.firstInstance);
}

Kld::HalStatus CommandExecutor::drawIndexedLinesInstanced(
	const Kld::OpDrawIndexedLinesInstanced& op)
{
	applyLineWidth(op.thickness);
	return drawElements(GL_LINES, op.indexCount, op.indexOffset, op.vertexOffset, op.instanceCount,
			    op.firstInstance);
}

Kld::HalStatus CommandExecutor::drawIndirect(const Kld::OpDrawIndirect& op)
{
	if (!graphicsPipelineBound(currentProgram_, computePipelineActive_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.drawCount == 0) {
		return Kld::HalOk;
	}
	// Non-indexed indirect commands are four 32-bit words (count, instanceCount,
	// firstVertex, baseInstance).
	if (op.stride != 0 && op.stride < 16) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the indirect stride is smaller than one command");
	}
	const std::uint32_t stride = op.stride != 0 ? op.stride : 16u;
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, object->name);
#if KALDIGL_IS_GLES
	// GLES 3.1 has single indirect draws only; a multi-draw range becomes a loop.
	for (std::uint32_t index = 0; index < op.drawCount; ++index) {
		glDrawArraysIndirect(GL_TRIANGLES,
				     reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)
								   + static_cast<std::uintptr_t>(index) * stride));
	}
#else
	if (op.drawCount > 1) {
		glMultiDrawArraysIndirect(GL_TRIANGLES,
					  reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)),
					  static_cast<GLsizei>(op.drawCount), static_cast<GLsizei>(stride));
	} else {
		glDrawArraysIndirect(GL_TRIANGLES,
				     reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)));
	}
#endif
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	pendingBarrierMask_ = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawIndexedIndirect(const Kld::OpDrawIndexedIndirect& op)
{
	if (!graphicsPipelineBound(currentProgram_, computePipelineActive_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.drawCount == 0) {
		return Kld::HalOk;
	}
	if (!indexBinding_.valid) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed indirect draw needs a bound index buffer");
	}
	// Indexed indirect commands are five 32-bit words.
	if (op.stride != 0 && op.stride < 20) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the indirect stride is smaller than one command");
	}
	const std::uint32_t stride = op.stride != 0 ? op.stride : 20u;
	const GLenum type = detail::indexType(indexBinding_.type);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, object->name);
#if KALDIGL_IS_GLES
	for (std::uint32_t index = 0; index < op.drawCount; ++index) {
		glDrawElementsIndirect(GL_TRIANGLES, type,
				       reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)
								     + static_cast<std::uintptr_t>(index) * stride));
	}
#else
	if (op.drawCount > 1) {
		glMultiDrawElementsIndirect(
			GL_TRIANGLES, type,
			reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)),
			static_cast<GLsizei>(op.drawCount), static_cast<GLsizei>(stride));
	} else {
		glDrawElementsIndirect(GL_TRIANGLES, type,
				       reinterpret_cast<const void*>(static_cast<std::uintptr_t>(op.offset)));
	}
#endif
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	pendingBarrierMask_ = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchCompute(const Kld::OpDispatchCompute& op)
{
	if (currentProgram_ == 0 || !computePipelineActive_) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no compute pipeline is bound");
	}
	glDispatchCompute(op.groupCountX, op.groupCountY, op.groupCountZ);
	// Targeted compute-output barrier: covers every stage that reads compute writes
	// while letting subsequent redundant image/buffer barriers short-circuit.
	constexpr GLbitfield kComputeBarrierBits =
		GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT
		| GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT
		| GL_COMMAND_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT;
	glMemoryBarrier(kComputeBarrierBits);
	pendingBarrierMask_ = kComputeBarrierBits;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchComputeIndirect(
	const Kld::OpDispatchComputeIndirect& op)
{
	if (currentProgram_ == 0 || !computePipelineActive_) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no compute pipeline is bound");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, object->name);
	glDispatchComputeIndirect(op.offset);
	glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, 0);
	constexpr GLbitfield kComputeBarrierBits =
		GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT
		| GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT
		| GL_COMMAND_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT;
	glMemoryBarrier(kComputeBarrierBits);
	pendingBarrierMask_ = kComputeBarrierBits;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::drawPatches(const Kld::OpDrawPatches& op)
{
	if (!graphicsPipelineBound(currentProgram_, computePipelineActive_)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no graphics pipeline is bound");
	}
	const GlPipelineObject* bound = boundPipeline_ != 0 ? pipeline(boundPipeline_) : nullptr;
	std::uint32_t controlPoints = op.controlPoints;
	if (controlPoints == 0 && bound != nullptr) {
		// The pipeline's size is the fallback, because that is the only copy Vulkan has.
		controlPoints = bound->patchControlPoints;
	}
	if (controlPoints == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a patch draw needs a control-point count: set it on the draw or on the "
			    "pipeline");
	}
	if (controlPoints > 32) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a patch has at most 32 control points");
	}
	if (bound != nullptr && bound->patchControlPoints != 0 && op.controlPoints != 0
	    && op.controlPoints != bound->patchControlPoints) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the draw's control-point count disagrees with the bound pipeline's");
	}
	if (op.patchCount == 0) {
		return Kld::HalOk;
	}
	glPatchParameteri(GL_PATCH_VERTICES, static_cast<GLint>(controlPoints));
	const std::uint64_t vertices =
		static_cast<std::uint64_t>(op.patchCount) * static_cast<std::uint64_t>(controlPoints);
	if (op.indexBuffer == 0) {
		const std::uint64_t first =
			static_cast<std::uint64_t>(op.firstPatch) * static_cast<std::uint64_t>(controlPoints);
		if (first + vertices > 0x7FFFFFFFull) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
		}
		glDrawArrays(GL_PATCHES, static_cast<GLint>(first), static_cast<GLsizei>(vertices));
		pendingBarrierMask_ = 0;
		return Kld::HalOk;
	}
	// The element width lives on `OpBindIndexBuffer`, so the draw names the buffer it was bound
	// with rather than guessing a width from the handle.
	if (!indexBinding_.valid || indexBinding_.buffer != op.indexBuffer) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "an indexed patch draw needs OpBindIndexBuffer to have bound the same buffer");
	}
	const std::uint32_t indexSize = indexBinding_.type == Kld::IndexType::Uint32 ? 4u : 2u;
	const std::uint64_t byteOffset = static_cast<std::uint64_t>(indexBinding_.offset)
		+ static_cast<std::uint64_t>(op.firstIndex) * indexSize;
	if (byteOffset > 0x7FFFFFFFull || vertices > 0x7FFFFFFFull) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the patch range is too large");
	}
	glDrawElementsBaseVertex(GL_PATCHES, static_cast<GLsizei>(vertices),
				 detail::indexType(indexBinding_.type),
				 reinterpret_cast<const void*>(static_cast<std::uintptr_t>(byteOffset)),
				 static_cast<GLint>(op.baseVertex));
	pendingBarrierMask_ = 0;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::dispatchMesh(const Kld::OpDispatchMesh& op)
{
#if KALDIGL_IS_GLES
	(void)op;
	return failUnsupported("OpenGL ES has no mesh-shader extension");
#else
	if (!meshShaderEnabled_ || glDrawMeshTasksNV == nullptr) {
		return failUnsupported("mesh shaders need GL_NV_mesh_shader, which this context does "
				       "not expose");
	}
	if (currentProgram_ == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "no pipeline is bound");
	}
	if (op.groupCountX == 0 || op.groupCountY == 0 || op.groupCountZ == 0) {
		return Kld::HalOk;
	}
	// NV_mesh_shader launches a one-dimensional task grid; Vulkan's three-dimensional dispatch
	// has no GL equivalent, so a caller that needs one is told rather than given a silently
	// truncated launch.
	if (op.groupCountY != 1 || op.groupCountZ != 1) {
		return failUnsupported("GL_NV_mesh_shader dispatches a one-dimensional task grid; the "
				       "y and z workgroup counts must be 1");
	}
	glDrawMeshTasksNV(0, op.groupCountX);
	// Mesh shader output is consumed by later commands (a following draw or a read), so the
	// barrier is the same conservative one a compute dispatch uses.
	constexpr GLbitfield kComputeBarrierBits =
		GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT
		| GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT
		| GL_COMMAND_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT;
	glMemoryBarrier(kComputeBarrierBits);
	pendingBarrierMask_ = kComputeBarrierBits;
	return Kld::HalOk;
#endif
}

Kld::HalStatus CommandExecutor::beginStreamOutput(const Kld::OpBeginStreamOutput& op)
{
	if (streamOutputActive_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "transform feedback is already active; end it before starting another");
	}
	GlBufferObject* object = buffer(op.buffer);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.buffer);
	}
	if (op.offset > object->size) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the transform feedback range starts outside the buffer");
	}
	const std::uint32_t remaining = object->size - op.offset;
	const std::uint32_t bytes = op.maxComponents != 0 ? op.maxComponents * 4u : remaining;
	if (bytes == 0 || bytes > remaining) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the transform feedback range is outside the buffer");
	}
	GLuint queryName = 0;
	if (op.query != 0) {
		GlQueryPoolObject* pool = queryPool(op.query);
		if (pool == nullptr) {
			return failInvalidHandle("query pool", op.query);
		}
		if (pool->type != Kld::QueryType::TransformFeedbackPrimitives) {
			return fail(Kld::HalStatusCode::InvalidResourceState,
				    "the stream-out query must come from a TransformFeedbackPrimitives pool");
		}
		if (pool->queries.empty()) {
			return fail(Kld::HalStatusCode::InvalidCommand, "the query pool has no slots");
		}
		queryName = pool->queries[0];
	}
	if (glBeginTransformFeedback == nullptr) {
		return failUnsupported("this context has no transform feedback");
	}
	glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, object->name, op.offset,
			  static_cast<GLsizeiptr>(bytes));
	if (queryName != 0) {
		// The primitive counter has to be running *before* the session starts, which is why the
		// pool is named on the begin command as well as on the end.
		glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queryName);
	}
	// One target and one primitive class is the portable subset the HAL promises: capture is
	// triangle-oriented, and the HAL has no topology field to say otherwise.
	glBeginTransformFeedback(GL_TRIANGLES);
	streamOutputActive_ = true;
	streamOutputQueryPool_ = op.query;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::endStreamOutput(const Kld::OpEndStreamOutput& op)
{
	if (!streamOutputActive_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndStreamOutput without a matching BeginStreamOutput");
	}
	if (op.query != 0 && op.query != streamOutputQueryPool_) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "EndStreamOutput names a query pool the begin command did not open");
	}
	if (op.query != 0 && queryPool(op.query) == nullptr) {
		return failInvalidHandle("query pool", op.query);
	}
	glEndTransformFeedback();
	if (streamOutputQueryPool_ != 0) {
		glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
	}
	glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
	streamOutputActive_ = false;
	streamOutputQueryPool_ = 0;
	return Kld::HalOk;
}

}
