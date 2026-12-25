/**
 * @file SceneGraphTests.cpp
 * @brief CPU scene graph, culling/picking, physics seam and ObjectUniforms seam tests.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteScenePicking.hpp>
#include <Lotte/Scene/LteSceneRender.hpp>
#include <Lotte/Scene/LteSceneSkin.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <memory>
#include <vector>

namespace {

using namespace Lotte;
using namespace Lotte::Scene;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayout;
using Lotte::Gfx::VertexLayoutBuilder;

std::shared_ptr<Gfx::MeshData> quadMesh()
{
	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Colour0)
		.build();
	auto mesh = std::make_shared<Gfx::MeshData>(layout);
	const float positions[4][3] { { -1.0f, -1.0f, 0.0f }, { 1.0f, -1.0f, 0.0f },
		{ 1.0f, 1.0f, 0.0f }, { -1.0f, 1.0f, 0.0f } };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float colour[4] { 1.0f, 1.0f, 1.0f, 1.0f };
	for (int vertex = 0; vertex < 4; ++vertex) {
		const std::uint32_t index = mesh->pushVertex();
		REQUIRE(mesh->setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh->setVertexChannel(index, VertexChannel::Normal, normal));
		REQUIRE(mesh->setVertexChannel(index, VertexChannel::Colour0, colour));
	}
	mesh->openSubmesh();
	const std::uint32_t indices[6] { 0, 1, 2, 0, 2, 3 };
	mesh->appendIndices(indices);
	mesh->closeSubmesh();
	return mesh;
}

std::shared_ptr<SceneMeshResource> quadResource()
{
	auto resource = std::make_shared<SceneMeshResource>();
	resource->name = "quad";
	resource->mesh = quadMesh();
	return resource;
}

std::shared_ptr<SceneMaterial> materialWithQueue(Material::RenderQueue queue)
{
	auto material = std::make_shared<SceneMaterial>();
	material->name = "material";
	auto description = std::make_shared<Material::MaterialDescription>();
	description->state.queue = queue;
	material->description = description;
	return material;
}

Gfx::Camera cameraLookingAtOrigin()
{
	Gfx::Camera camera;
	camera.lookAt(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, 0.0f));
	camera.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);
	return camera;
}

class MockPhysics : public ScenePhysics {
public:
	ScenePhysicsBodyId attach(SceneNode& node) override
	{
		++attachCount;
		attachedNode = node.id();
		nodeTransform = dynamic_cast<SceneTransform*>(&node);
		return 77;
	}
	void detach(ScenePhysicsBodyId body) override
	{
		if (body == 77)
			++detachCount;
	}
	void step(SceneUpdateContext& context) override
	{
		++stepCount;
		lastTime = context.simulationTime;
	}
	void sync(SceneGraph&) override
	{
		++syncCount;
		if (nodeTransform != nullptr)
			nodeTransform->setPosition(glm::dvec3(4.0, 2.0, 0.0));
	}

	int attachCount = 0;
	int detachCount = 0;
	int stepCount = 0;
	int syncCount = 0;
	double lastTime = 0.0;
	SceneNodeId attachedNode = InvalidSceneNodeId;
	SceneTransform* nodeTransform = nullptr;
};

} // namespace

TEST_CASE("SceneGroup owns children with single parent and stable ids", "[scene][graph]")
{
	SceneGraph graph;
	auto first = std::make_shared<SceneGroup>("first");
	auto second = std::make_shared<SceneGroup>("second");
	CHECK(first->id() != InvalidSceneNodeId);
	CHECK(first->id() != second->id());
	REQUIRE(graph.addChild(first));
	REQUIRE(first->addChild(second));
	CHECK(graph.childCount() == 1u);
	CHECK(first->childCount() == 1u);
	CHECK(second->parent() == first.get());
	CHECK(graph.findNode(second->id()) == second.get());
	CHECK_FALSE(first->addChild(second));
	CHECK_FALSE(graph.addChild(second));
	REQUIRE(first->removeChild(second.get()));
	CHECK(second->parent() == nullptr);
	CHECK(graph.findNode(second->id()) == nullptr);
}

TEST_CASE("SceneTransform composes TRS and world matrices in double precision",
	"[scene][transform]")
{
	SceneGraph graph;
	auto parent = std::make_shared<SceneTransform>("parent");
	auto child = std::make_shared<SceneTransform>("child");
	parent->setPosition(glm::dvec3(10.0, 0.0, 0.0));
	child->setPosition(glm::dvec3(0.0, 2.0, 0.0));
	child->setRotation(glm::angleAxis(glm::radians(90.0), glm::dvec3(0.0, 0.0, 1.0)));
	child->setScale(glm::dvec3(2.0));
	REQUIRE(parent->addChild(child));
	REQUIRE(graph.addChild(parent));
	updateScene(graph, SceneUpdateContext {});
	const glm::dvec3 worldOrigin = glm::dvec3(child->worldMatrix()[3]);
	CHECK(worldOrigin.x == Catch::Approx(10.0));
	CHECK(worldOrigin.y == Catch::Approx(2.0));
	CHECK(worldOrigin.z == Catch::Approx(0.0));
	const glm::dvec3 point = glm::dvec3(child->worldMatrix() * glm::dvec4(1.0, 0.0, 0.0, 1.0));
	CHECK(point.x == Catch::Approx(10.0));
	CHECK(point.y == Catch::Approx(4.0));

	child->setWorldMatrix(glm::translate(glm::dmat4(1.0), glm::dvec3(15.0, 3.0, 0.0)));
	updateScene(graph, SceneUpdateContext {});
	CHECK(glm::dvec3(child->worldMatrix()[3]).x == Catch::Approx(15.0));
	CHECK(child->localMatrix()[3].x == Catch::Approx(5.0));

	auto absolute = std::make_shared<SceneMatrixTransform>(
		glm::translate(glm::dmat4(1.0), glm::dvec3(3.0, 4.0, 5.0)), "absolute");
	absolute->setReferenceFrame(SceneReferenceFrame::Absolute);
	REQUIRE(parent->addChild(absolute));
	updateScene(graph, SceneUpdateContext {});
	CHECK(glm::dvec3(absolute->worldMatrix()[3]).x == Catch::Approx(3.0));
}

TEST_CASE("Scene bounds transform mesh bounds and union groups", "[scene][bounds]")
{
	SceneGraph graph;
	auto transform = std::make_shared<SceneTransform>("transform");
	transform->setPosition(glm::dvec3(10.0, 0.0, 0.0));
	auto mesh = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "quad");
	REQUIRE(transform->addChild(mesh));
	REQUIRE(graph.addChild(transform));
	updateScene(graph, SceneUpdateContext {});
	const Elv::Util::Aabb& bounds = mesh->worldBounds();
	REQUIRE_FALSE(bounds.isEmpty());
	CHECK(bounds.minimum.x == Catch::Approx(9.0f));
	CHECK(bounds.maximum.x == Catch::Approx(11.0f));
	CHECK(bounds.minimum.y == Catch::Approx(-1.0f));
	CHECK(bounds.maximum.y == Catch::Approx(1.0f));
	const Elv::Util::Aabb& groupBounds = graph.worldBounds();
	CHECK(groupBounds.maximum.x == Catch::Approx(11.0f));
	transform->setPosition(glm::dvec3(20.0, 0.0, 0.0));
	updateScene(graph, SceneUpdateContext {});
	CHECK(mesh->worldBounds().minimum.x == Catch::Approx(19.0f));
}

TEST_CASE("Scene traversal masks and switch layers select children", "[scene][visitor]")
{
	SceneGraph graph;
	auto sw = std::make_shared<SceneSwitch>("switch");
	auto visible = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "visible");
	auto hidden = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "hidden");
	REQUIRE(sw->addChild(visible, SceneMasks::Default));
	REQUIRE(sw->addChild(hidden, SceneMasks::Transparent));
	REQUIRE(graph.addChild(sw));
	updateScene(graph, SceneUpdateContext {});
	SceneCullSettings settings;
	settings.mask.include = SceneMasks::Default;
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin(), settings);
	REQUIRE(draws.size() == 1u);
	CHECK(draws.front().node == visible->id());
}

TEST_CASE("Culling produces sorted draws and rejects out-of-frustum meshes", "[scene][cull]")
{
	SceneGraph graph;
	auto nearMesh = std::make_shared<SceneStaticMesh>(quadResource(),
		materialWithQueue(Material::RenderQueue::Transparent), "near");
	auto farTransform = std::make_shared<SceneTransform>("far");
	farTransform->setPosition(glm::dvec3(0.0, 0.0, -2.0));
	auto farMesh = std::make_shared<SceneStaticMesh>(quadResource(),
		materialWithQueue(Material::RenderQueue::Opaque), "far");
	REQUIRE(farTransform->addChild(farMesh));
	REQUIRE(graph.addChild(nearMesh));
	REQUIRE(graph.addChild(farTransform));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 2u);
	CHECK(draws.front().queue == Material::RenderQueue::Opaque);
	CHECK(draws.back().queue == Material::RenderQueue::Transparent);

	Gfx::Camera away;
	away.lookAt(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, 10.0f));
	away.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);
	CHECK(cullScene(graph, away).empty());
}

TEST_CASE("SceneLod selects a child from screen-space error", "[scene][lod]")
{
	Gfx::LodChain chain;
	chain.thresholds = { 100.0f, 10.0f };
	SceneLod lod(chain);
	auto finest = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "finest");
	auto middle = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "middle");
	auto coarse = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "coarse");
	REQUIRE(lod.addChild(finest));
	REQUIRE(lod.addChild(middle));
	REQUIRE(lod.addChild(coarse));
	CHECK(lod.select(1000.0f) == 0u);
	CHECK(lod.select(50.0f) == 1u);
	CHECK(lod.select(5.0f) == 2u);
	CHECK(lod.selectedChild(50.0f) == middle);
	CHECK(lod.selectedChild(5.0f) == coarse);
}

TEST_CASE("Scene picking returns the closest leaf hit", "[scene][pick]")
{
	SceneGraph graph;
	auto mesh = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "quad");
	REQUIRE(graph.addChild(mesh));
	updateScene(graph, SceneUpdateContext {});
	Elv::Util::Ray ray;
	ray.origin = glm::vec3(0.0f, 0.0f, 5.0f);
	ray.direction = glm::vec3(0.0f, 0.0f, -1.0f);
	ScenePickVisitor pick(ray);
	graph.accept(pick);
	REQUIRE(pick.hit());
	const ScenePickResult hit = pick.closest();
	CHECK(hit.node == mesh->id());
	CHECK(hit.distance == Catch::Approx(5.0f));
	CHECK(hit.point.z == Catch::Approx(0.0f));
	REQUIRE(hit.nodePath.size() == 2u);
	CHECK(hit.nodePath.front() == graph.id());
	CHECK(hit.nodePath.back() == mesh->id());
}

TEST_CASE("Scene physics seam attaches, steps, syncs and detaches", "[scene][physics]")
{
	SceneGraph graph;
	auto node = std::make_shared<SceneTransform>("body");
	REQUIRE(graph.addChild(node));
	auto physics = std::make_shared<MockPhysics>();
	graph.setPhysics(physics);
	CHECK(graph.attachPhysics(*node, true) == 77u);
	CHECK(node->physicsBinding().body == 77u);
	CHECK(node->physicsBinding().kinematic);
	CHECK(physics->attachCount == 1);
	CHECK(physics->attachedNode == node->id());
	SceneUpdateContext context;
	context.simulationTime = 3.5;
	graph.stepPhysics(context);
	CHECK(physics->stepCount == 1);
	CHECK(physics->syncCount == 1);
	CHECK(physics->lastTime == Catch::Approx(3.5));
	updateScene(graph, SceneUpdateContext {});
	CHECK(node->worldMatrix()[3].x == Catch::Approx(4.0));
	graph.detachPhysics(*node);
	CHECK(node->physicsBinding().body == 0u);
	CHECK(physics->detachCount == 1);
}

TEST_CASE("Scene animation tracks drive transforms and visibility", "[scene][animation]")
{
	SceneGraph graph;
	auto node = std::make_shared<SceneTransform>("animated");
	REQUIRE(graph.addChild(node));
	SceneAnimation animation;
	animation.duration = 1.0;
	animation.loop = false;
	SceneAnimationTrack translation;
	translation.target = node->id();
	translation.path = SceneAnimationPath::Translation;
	translation.keys = { { 0.0, glm::dvec4(0.0, 0.0, 0.0, 0.0) },
		{ 1.0, glm::dvec4(10.0, 0.0, 0.0, 0.0) } };
	animation.tracks.push_back(translation);
	animation.notifies = { { "footstep", 0.5f } };
	SceneAnimationManager manager;
	manager.add(std::make_shared<SceneAnimation>(animation));
	SceneUpdateContext context;
	context.simulationTime = 0.5;
	manager.update(graph, context);
	updateScene(graph, context);
	CHECK(node->position().x == Catch::Approx(5.0));
	CHECK(node->worldMatrix()[3].x == Catch::Approx(5.0));
	const std::vector<Asset::FiredNotify> events = manager.advanceNotifies(0.0, 0.6);
	REQUIRE(events.size() == 1u);
	CHECK(events.front().name == "footstep");
}

TEST_CASE("Scene animation clips blend by weight and apply in priority order", "[scene][animation]")
{
	SceneGraph graph;
	auto node = std::make_shared<SceneTransform>("animated");
	REQUIRE(graph.addChild(node));
	const auto makeClip = [&node](double x, int priority, float weight, bool additive) {
		auto clip = std::make_shared<SceneAnimation>();
		clip->duration = 1.0;
		clip->loop = false;
		clip->priority = priority;
		clip->weight = weight;
		clip->additive = additive;
		SceneAnimationTrack translation;
		translation.target = node->id();
		translation.path = SceneAnimationPath::Translation;
		translation.keys = { { 0.0, glm::dvec4(x, 0.0, 0.0, 0.0) } };
		clip->tracks.push_back(translation);
		return clip;
	};
	SceneAnimationManager manager;
	// Added high priority first: the manager sorts, so the low priority clip writes first and
	// the high priority clip blends over it.
	auto high = makeClip(10.0, 5, 1.0f, false);
	auto low = makeClip(0.0, 0, 1.0f, false);
	manager.add(high);
	manager.add(low);
	SceneUpdateContext context;
	context.simulationTime = 0.0;
	manager.update(graph, context);
	CHECK(node->position().x == Catch::Approx(10.0));
	// A half-weighted high priority clip lands on the midpoint of the low one's value.
	high->weight = 0.5f;
	manager.update(graph, context);
	CHECK(node->position().x == Catch::Approx(5.0));
	// An additive layer adds its weighted amount on top of whatever the lower clips wrote.
	auto additive = makeClip(2.0, 9, 0.25f, true);
	manager.add(additive);
	manager.update(graph, context);
	CHECK(node->position().x == Catch::Approx(5.5));
	// A faded-out clip does nothing at all.
	high->weight = 0.0f;
	additive->weight = 0.0f;
	manager.update(graph, context);
	CHECK(node->position().x == Catch::Approx(0.0));
}

TEST_CASE("SceneSkinNode composes the joint palette from animated joint world transforms",
	"[scene][skin]")
{
	SceneGraph graph;
	// The skin node is added before the joints and is visited before them: a skin must not
	// depend on where its joints sit in the traversal, or the palette would lag one frame.
	auto skin = std::make_shared<SceneSkinNode>("skin");
	REQUIRE(graph.addChild(skin));
	auto parent = std::make_shared<SceneTransform>("joint");
	REQUIRE(graph.addChild(parent));
	auto child = std::make_shared<SceneTransform>("child");
	child->setPosition(glm::dvec3(0.0, 2.0, 0.0));
	REQUIRE(parent->addChild(child));

	skin->setJoints({ parent, child });
	skin->setInverseBindMatrices({ glm::mat4(1.0f),
		glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f))) });
	REQUIRE(skin->jointCount() == 2u);
	REQUIRE(skin->palette().jointCount() == 2u);
	const std::uint64_t setRevision = skin->revision();

	// The clip moves the parent by four units: both palette entries follow, because the child's
	// world transform composes through it and its own bind matrix cancels the 2-unit offset.
	SceneAnimation animation;
	animation.loop = false;
	SceneAnimationTrack track;
	track.target = parent->id();
	track.path = SceneAnimationPath::Translation;
	track.keys = { { 0.0, glm::dvec4(0.0, 0.0, 0.0, 0.0) },
		{ 1.0, glm::dvec4(0.0, 4.0, 0.0, 0.0) } };
	animation.tracks.push_back(track);
	SceneAnimationManager manager;
	manager.add(std::make_shared<SceneAnimation>(animation));
	SceneUpdateContext context;
	context.simulationTime = 1.0;
	manager.update(graph, context);
	updateScene(graph, context);
	CHECK(skin->palette().matrices()[0][3].y == Catch::Approx(4.0f));
	CHECK(skin->palette().matrices()[1][3].y == Catch::Approx(4.0f));
	const std::uint64_t poseRevision = skin->revision();
	CHECK(poseRevision != setRevision);

	// Nothing moved: the palette is not recomposed and the revision stays put.
	updateScene(graph, context);
	CHECK(skin->revision() == poseRevision);

	// A skin with no bind matrices binds identity (glTF's absent accessor), and a null joint
	// stays at identity too.
	auto bare = std::make_shared<SceneSkinNode>("bare");
	REQUIRE(graph.addChild(bare));
	bare->setJoints({ parent, nullptr });
	bare->update(SceneUpdateContext {});
	CHECK(bare->palette().matrices()[0][3].y == Catch::Approx(4.0f));
	CHECK(bare->palette().matrices()[1] == glm::mat4(1.0f));
}

namespace {

std::vector<Kld::GfxOp> writeOps(CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

bool hasBoundObjectUniforms(const std::vector<Kld::GfxOp>& ops)
{
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer
			&& op.opt.opBindUniformBuffer.slot == 4
			&& op.opt.opBindUniformBuffer.size == sizeof(Gfx::ObjectUniforms))
			return true;
	}
	return false;
}

Gfx::Pipeline pipelineFor(const Gfx::VertexLayout& layout, const char* vertex,
		const char* fragment)
{
	const Gfx::EmbeddedShader& vs = Gfx::embeddedShader(vertex);
	const Gfx::EmbeddedShader& fs = Gfx::embeddedShader(fragment);
	return Gfx::Pipeline { { Gfx::ShaderBinary(vs.stage, vs.wordSpan()),
		Gfx::ShaderBinary(fs.stage, fs.wordSpan()) }, layout.attributes(), layout.stride() };
}

} // namespace

TEST_CASE("Scene light nodes collect into the frame and punctual light blocks", "[scene][render]")
{
	SceneGraph graph;
	auto directional = std::make_shared<SceneLight>(SceneLight::Kind::Directional, "sun");
	directional->setColour(glm::fvec3(0.5f, 0.25f, 0.125f));
	directional->setIntensity(2.0f);
	REQUIRE(graph.addChild(directional));
	auto pointTransform = std::make_shared<SceneTransform>("point-pose");
	pointTransform->setPosition(glm::dvec3(2.0, 3.0, 4.0));
	auto point = std::make_shared<SceneLight>(SceneLight::Kind::Point, "lamp");
	point->setColour(glm::fvec3(1.0f, 0.5f, 0.25f));
	point->setIntensity(3.0f);
	point->setRange(7.0f);
	REQUIRE(pointTransform->addChild(point));
	REQUIRE(graph.addChild(pointTransform));
	updateScene(graph, SceneUpdateContext {});
	const SceneLightFrame lights = collectSceneLights(graph);
	CHECK(lights.lightDirection.z == Catch::Approx(1.0f));
	CHECK(lights.lightColour.x == Catch::Approx(1.0f));
	CHECK(lights.punctual.count.x == 1u);
	CHECK(lights.punctual.positionRange[0].x == Catch::Approx(2.0f));
	CHECK(lights.punctual.positionRange[0].y == Catch::Approx(3.0f));
	CHECK(lights.punctual.positionRange[0].z == Catch::Approx(4.0f));
	CHECK(lights.punctual.positionRange[0].w == Catch::Approx(3.0f));
	CHECK(lights.punctual.colourIntensity[0].w == Catch::Approx(7.0f));
	const SceneLightFrame shifted = collectSceneLights(graph, glm::fvec3(1.0f, 1.0f, 1.0f));
	CHECK(shifted.punctual.positionRange[0].x == Catch::Approx(1.0f));
}

TEST_CASE("Shadow caster filtering respects node flags", "[scene][cull][shadow]")
{
	SceneGraph graph;
	auto caster = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "caster");
	auto receiver = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "receiver");
	receiver->setCastsShadow(false);
	REQUIRE(graph.addChild(caster));
	REQUIRE(graph.addChild(receiver));
	updateScene(graph, SceneUpdateContext {});
	SceneCullSettings settings;
	settings.shadowCastersOnly = true;
	const SceneDrawList casters = cullScene(graph, cameraLookingAtOrigin(), settings);
	REQUIRE(casters.size() == 1u);
	CHECK(casters.front().node == caster->id());
	CHECK(casters.front().castsShadow);
}

TEST_CASE("SceneLayer intersects a subtree mask", "[scene][visitor]")
{
	SceneGraph graph;
	auto layer = std::make_shared<SceneLayer>(SceneMasks::Default, "layer");
	auto visible = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "visible");
	auto hidden = std::make_shared<SceneStaticMesh>(quadResource(), nullptr, "hidden");
	hidden->setMask(SceneMasks::Transparent);
	REQUIRE(layer->addChild(visible));
	REQUIRE(layer->addChild(hidden));
	REQUIRE(graph.addChild(layer));
	updateScene(graph, SceneUpdateContext {});
	SceneCullSettings settings;
	settings.mask.include = SceneMasks::Default;
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin(), settings);
	REQUIRE(draws.size() == 1u);
	CHECK(draws.front().node == visible->id());
}

TEST_CASE("SceneRenderAdapter feeds ObjectUniforms into the forward pass", "[scene][render]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const auto mesh = quadResource();
	const Gfx::Pipeline pipeline = pipelineFor(mesh->mesh->vertexLayout(), "lambert.vert",
		"lambert.frag");
	Gfx::ForwardPass pass = Gfx::ForwardPass::create(factory, pipeline);
	REQUIRE(pass.isValid());
	Gfx::RenderTargetDescription description;
	description.width = 64;
	description.height = 32;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());

	SceneGraph graph;
	auto node = std::make_shared<SceneStaticMesh>(mesh, nullptr, "quad");
	REQUIRE(graph.addChild(node));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 1u);
	SceneRenderCache cache;
	SceneRenderAdapter adapter(factory, cache);
	adapter.recordForward(pass, target, Gfx::FrameUniforms {}, draws);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(hasBoundObjectUniforms(ops));

	SceneRenderCache originCache;
	SceneRenderAdapter originAdapter(factory, originCache);
	originAdapter.setFloatingOrigin(Gfx::FloatingOrigin { glm::vec3(1.0f, 0.0f, 0.0f) });
	originAdapter.recordForward(pass, target, Gfx::FrameUniforms {}, draws);
	CHECK(pass.objectUniforms().model[3].x == Catch::Approx(-1.0f));
}

TEST_CASE("SceneRenderAdapter records an instanced draw through createInstanced", "[scene][render]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const auto mesh = quadResource();
	const Gfx::Pipeline pipeline = pipelineFor(mesh->mesh->vertexLayout(), "lambert_instanced.vert",
		"lambert.frag");
	Gfx::ForwardPass pass = Gfx::ForwardPass::createInstanced(factory, pipeline);
	REQUIRE(pass.isValid());
	REQUIRE(pass.instanced());
	Gfx::RenderTargetDescription description;
	description.width = 64;
	description.height = 32;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());

	Gfx::InstanceRecord first;
	first.model = glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 0.0f, 0.0f));
	Gfx::InstanceRecord second;
	second.model = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
	const std::vector<Gfx::InstanceRecord> records { first, second };
	auto instanced = std::make_shared<SceneInstancedMesh>(mesh, nullptr, records, "instanced");
	SceneGraph graph;
	REQUIRE(graph.addChild(instanced));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 1u);
	CHECK(draws.front().instanced);
	CHECK(draws.front().range.instanceCount == 2u);
	SceneRenderCache cache;
	SceneRenderAdapter adapter(factory, cache);
	adapter.recordForward(pass, target, Gfx::FrameUniforms {}, draws);
	CHECK(pass.instanceCount() == 2u);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(hasBoundObjectUniforms(ops));
}

TEST_CASE("SceneRenderAdapter records an instanced morph draw through createInstancedMorphed",
	"[scene][render][morph][instanced]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const auto resource = quadResource();
	auto morphSet = std::make_shared<Gfx::MorphTargetSet>();
	morphSet->setVertexCount(4);
	Gfx::MorphTarget morphTarget;
	morphTarget.positions = { glm::fvec3(0.1f, 0.0f, 0.0f), glm::fvec3(0.0f, 0.1f, 0.0f),
		glm::fvec3(0.0f, 0.0f, 0.1f), glm::fvec3(0.1f, 0.1f, 0.0f) };
	REQUIRE(morphSet->addTarget(morphTarget));
	morphSet->setWeight(0, 0.5f);
	const Gfx::Pipeline pipeline = pipelineFor(resource->mesh->vertexLayout(),
		"lambert_instanced_morph.vert", "lambert.frag");
	Gfx::ForwardPass pass = Gfx::ForwardPass::createInstancedMorphed(factory, pipeline);
	REQUIRE(pass.isValid());
	CHECK(pass.instanced());
	CHECK(pass.morphing());
	Gfx::RenderTargetDescription description;
	description.width = 64;
	description.height = 32;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());

	Gfx::InstanceRecord first;
	first.model = glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 0.0f, 0.0f));
	Gfx::InstanceRecord second;
	second.model = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
	const std::vector<Gfx::InstanceRecord> records { first, second };
	auto instanced = std::make_shared<SceneInstancedMesh>(resource, nullptr, records, "instanced");
	instanced->setMorphTargets(morphSet);
	instanced->setMorphVertexBase(0u);
	SceneGraph graph;
	REQUIRE(graph.addChild(instanced));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 1u);
	CHECK(draws.front().instanced);
	CHECK(draws.front().morphTargets == morphSet.get());
	SceneRenderCache cache;
	SceneRenderAdapter adapter(factory, cache);
	adapter.recordForward(pass, target, Gfx::FrameUniforms {}, draws);
	CHECK(pass.instanceCount() == 2u);
	// Both bindings are recorded: the instance buffer at storage slot 1 and the morph texels
	// at slot 6, next to the morph uniform block at slot 5.
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	bool instanceStorage = false;
	bool morphStorage = false;
	bool morphUniform = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageBuffer
			&& op.opt.opBindStorageBuffer.slot == 1u)
			instanceStorage = true;
		if (op.opcode == Kld::Opcode::BindStorageBuffer
			&& op.opt.opBindStorageBuffer.slot == 6u)
			morphStorage = true;
		if (op.opcode == Kld::Opcode::BindUniformBuffer && op.opt.opBindUniformBuffer.slot == 5u)
			morphUniform = true;
	}
	CHECK(instanceStorage);
	CHECK(morphStorage);
	CHECK(morphUniform);
}

TEST_CASE("SceneRenderAdapter feeds ObjectUniforms into the shadow pass",
	"[scene][render][shadow][object]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const auto mesh = quadResource();
	const Gfx::Pipeline pipeline = pipelineFor(mesh->mesh->vertexLayout(), "shadow.vert",
		"shadow.frag");
	Gfx::ShadowPass pass = Gfx::ShadowPass::create(factory, pipeline);
	REQUIRE(pass.isValid());
	Gfx::RenderTargetDescription description;
	description.width = 32;
	description.height = 32;
	description.depth = true;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());

	SceneGraph graph;
	auto node = std::make_shared<SceneStaticMesh>(mesh, nullptr, "quad");
	REQUIRE(graph.addChild(node));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 1u);
	SceneRenderCache cache;
	SceneRenderAdapter adapter(factory, cache);
	adapter.recordShadow(pass, target, glm::mat4(1.0f), draws);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(hasBoundObjectUniforms(ops));
}

TEST_CASE("ForwardPass object uniforms upload only when the model changes", "[forwardpass][object]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Colour0)
		.build();
	const Gfx::Pipeline pipeline = pipelineFor(layout, "lambert.vert", "lambert.frag");
	Gfx::ForwardPass pass = Gfx::ForwardPass::create(factory, pipeline);
	REQUIRE(pass.isValid());
	const Gfx::ObjectUniforms identity {};
	CHECK(pass.objectUniforms().model == identity.model);
	Gfx::ObjectUniforms moved;
	moved.model = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
	pass.setObjectUniforms(moved);
	const std::vector<Kld::GfxOp> afterMove = writeOps(commands);
	const std::size_t createCount = static_cast<std::size_t>(std::count_if(afterMove.begin(),
		afterMove.end(), [](const Kld::GfxOp& op) { return op.opcode == Kld::Opcode::CreateBufferObject; }));
	pass.setObjectUniforms(moved);
	const std::vector<Kld::GfxOp> afterSame = writeOps(commands);
	const std::size_t createCountAfterSame = static_cast<std::size_t>(std::count_if(
		afterSame.begin(), afterSame.end(),
		[](const Kld::GfxOp& op) { return op.opcode == Kld::Opcode::CreateBufferObject; }));
	CHECK(createCount == createCountAfterSame);
}


TEST_CASE("SceneRenderAdapter records a SceneMorphNode through a morph pass",
	"[scene][render][morph]")
{
	CommandBuffer commands;
	Gfx::ResourceFactory factory(commands);
	const auto resource = quadResource();
	auto morphSet = std::make_shared<Gfx::MorphTargetSet>();
	morphSet->setVertexCount(4);
	Gfx::MorphTarget morphTarget;
	morphTarget.positions = { glm::fvec3(0.1f, 0.0f, 0.0f), glm::fvec3(0.0f, 0.1f, 0.0f),
		glm::fvec3(0.0f, 0.0f, 0.1f), glm::fvec3(0.1f, 0.1f, 0.0f) };
	REQUIRE(morphSet->addTarget(morphTarget));
	morphSet->setWeight(0, 0.75f);
	auto node = std::make_shared<SceneMorphNode>(resource, nullptr, morphSet, "morph");

	SceneGraph graph;
	REQUIRE(graph.addChild(node));
	updateScene(graph, SceneUpdateContext {});
	const SceneDrawList draws = cullScene(graph, cameraLookingAtOrigin());
	REQUIRE(draws.size() == 1u);
	CHECK(draws.front().morphTargets == morphSet.get());

	const Gfx::Pipeline pipeline = pipelineFor(resource->mesh->vertexLayout(),
		"lambert_morph.vert", "lambert.frag");
	Gfx::ForwardPass pass = Gfx::ForwardPass::createMorphed(factory, pipeline);
	REQUIRE(pass.isValid());
	REQUIRE(pass.morphing());
	Gfx::RenderTargetDescription description;
	description.width = 64;
	description.height = 32;
	const Gfx::RenderTarget target = Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	SceneRenderCache cache;
	SceneRenderAdapter adapter(factory, cache);
	adapter.recordForward(pass, target, Gfx::FrameUniforms {}, draws);
	const Gfx::UploadedMorphTargets* uploaded =
		cache.acquireMorphTargets(factory, *morphSet);
	REQUIRE(uploaded != nullptr);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	bool morphUniform = false;
	bool morphStorage = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer && op.opt.opBindUniformBuffer.slot == 5u)
			morphUniform = true;
		if (op.opcode == Kld::Opcode::BindStorageBuffer && op.opt.opBindStorageBuffer.slot == 6u
			&& op.opt.opBindStorageBuffer.buffer == uploaded->handle())
			morphStorage = true;
	}
	CHECK(morphUniform);
	CHECK(morphStorage);

	Gfx::ShadowPass shadow = Gfx::ShadowPass::createMorphed(factory,
		pipelineFor(resource->mesh->vertexLayout(), "shadow_morph.vert", "shadow.frag"));
	REQUIRE(shadow.isValid());
	REQUIRE(shadow.morphing());
	Gfx::RenderTargetDescription shadowDescription;
	shadowDescription.width = 32;
	shadowDescription.height = 32;
	shadowDescription.depth = true;
	const Gfx::RenderTarget shadowTarget = Gfx::RenderTarget::create(factory, shadowDescription);
	REQUIRE(shadowTarget.isValid());
	adapter.recordShadow(shadow, shadowTarget, glm::mat4(1.0f), draws);
	const std::vector<Kld::GfxOp> shadowOps = writeOps(commands);
	bool shadowMorphUniform = false;
	bool shadowMorphStorage = false;
	for (const Kld::GfxOp& op : shadowOps) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer && op.opt.opBindUniformBuffer.slot == 5u)
			shadowMorphUniform = true;
		if (op.opcode == Kld::Opcode::BindStorageBuffer && op.opt.opBindStorageBuffer.slot == 6u
			&& op.opt.opBindStorageBuffer.buffer == uploaded->handle())
			shadowMorphStorage = true;
	}
	CHECK(shadowMorphUniform);
	CHECK(shadowMorphStorage);
}

