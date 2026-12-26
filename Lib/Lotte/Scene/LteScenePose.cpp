#include <Lotte/Scene/LteScenePose.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Scene {

namespace {

glm::dquat normalizeQuat(const glm::dquat& q) noexcept {
	const double len = glm::length(q);
	return len > 1e-12 ? (q / len) : glm::dquat(1.0, 0.0, 0.0, 0.0);
}

glm::dquat slerpShortest(const glm::dquat& aIn, const glm::dquat& bIn, double t) noexcept {
	const glm::dquat a = normalizeQuat(aIn);
	glm::dquat b = normalizeQuat(bIn);
	if (glm::dot(a, b) < 0.0) b = -b;
	return normalizeQuat(glm::slerp(a, b, std::clamp(t, 0.0, 1.0)));
}

glm::dquat rotationFromTo(const glm::dvec3& fromIn, const glm::dvec3& toIn) noexcept {
	const double lf = glm::length(fromIn);
	const double lt = glm::length(toIn);
	if (lf <= 1e-12 || lt <= 1e-12) return glm::dquat(1.0, 0.0, 0.0, 0.0);
	const glm::dvec3 from = fromIn / lf;
	const glm::dvec3 to = toIn / lt;
	const double d = std::clamp(glm::dot(from, to), -1.0, 1.0);
	if (d > 1.0 - 1e-12) return glm::dquat(1.0, 0.0, 0.0, 0.0);
	if (d < -1.0 + 1e-12) {
		glm::dvec3 ortho = glm::cross(glm::dvec3(1.0, 0.0, 0.0), from);
		if (glm::length(ortho) < 1e-6) ortho = glm::cross(glm::dvec3(0.0, 1.0, 0.0), from);
		return glm::angleAxis(glm::pi<double>(), glm::normalize(ortho));
	}
	const glm::dvec3 axis = glm::cross(from, to);
	return normalizeQuat(glm::dquat(1.0 + d, axis.x, axis.y, axis.z));
}

double extractYaw(const glm::dquat& qIn) noexcept {
	const glm::dquat q = normalizeQuat(qIn);
	const glm::dvec3 forward = q * glm::dvec3(0.0, 0.0, 1.0);
	return std::atan2(forward.x, forward.z);
}

double wrapAngle(double angle) noexcept {
	while (angle > glm::pi<double>()) angle -= glm::two_pi<double>();
	while (angle < -glm::pi<double>()) angle += glm::two_pi<double>();
	return angle;
}

glm::dquat extractWorldRotation(const SceneNode& node) noexcept {
	const glm::dmat4& m = node.worldMatrix();
	glm::dmat3 r;
	for (int c = 0; c < 3; ++c) {
		const glm::dvec3 col(m[c]);
		const double len = glm::length(col);
		r[c] = len > 1e-12 ? (col / len) : glm::dvec3(c == 0 ? 1.0 : 0.0, c == 1 ? 1.0 : 0.0, c == 2 ? 1.0 : 0.0);
	}
	return normalizeQuat(glm::quat_cast(r));
}

glm::dmat4 parentWorldMatrix(const SceneNode& node) noexcept {
	const SceneNode* parent = node.parent();
	if (parent == nullptr) return glm::dmat4(1.0);
	parent->refreshWorldTransform();
	return parent->worldMatrix();
}

glm::dquat parentWorldRotation(const SceneNode& node) noexcept {
	const SceneNode* parent = node.parent();
	if (parent == nullptr) return glm::dquat(1.0, 0.0, 0.0, 0.0);
	parent->refreshWorldTransform();
	return extractWorldRotation(*parent);
}

} // namespace

// ---------------------------------------------------------------------------
// RigPose
// ---------------------------------------------------------------------------

RigPose RigPose::captureFromGraph(const SceneGraph& graph, std::span<const SceneNodeId> jointIds) {
	RigPose pose;
	pose.jointIds_.assign(jointIds.begin(), jointIds.end());
	pose.joints_.resize(jointIds.size());
	for (std::size_t i = 0; i < jointIds.size(); ++i) {
		const SceneNode* node = graph.findNode(jointIds[i]);
		if (const auto* transform = dynamic_cast<const SceneTransform*>(node)) {
			pose.joints_[i].translation = transform->position();
			pose.joints_[i].rotation = normalizeQuat(transform->rotation());
			pose.joints_[i].scale = transform->scale();
		}
	}
	return pose;
}

RigPose RigPose::captureFromSkin(const SceneSkinNode& skin) {
	const auto& joints = skin.joints();
	RigPose pose;
	pose.jointIds_.reserve(joints.size());
	pose.joints_.reserve(joints.size());
	for (const auto& joint : joints) {
		if (joint != nullptr) {
			pose.jointIds_.push_back(joint->id());
			JointPose jp;
			if (const auto* transform = dynamic_cast<const SceneTransform*>(joint.get())) {
				jp.translation = transform->position();
				jp.rotation = normalizeQuat(transform->rotation());
				jp.scale = transform->scale();
			}
			pose.joints_.push_back(jp);
		} else {
			pose.jointIds_.push_back(InvalidSceneNodeId);
			pose.joints_.push_back(JointPose {});
		}
	}
	return pose;
}

void RigPose::sampleAnimation(const SceneAnimation& clip, double time) {
	double sampleTime = time;
	if (clip.duration > 0.0 && clip.loop) {
		sampleTime = std::fmod(sampleTime * clip.speed, clip.duration);
		if (sampleTime < 0.0) sampleTime += clip.duration;
	} else if (clip.duration > 0.0) {
		sampleTime = std::clamp(sampleTime * clip.speed, 0.0, clip.duration);
	} else {
		sampleTime *= clip.speed;
	}

	for (const SceneAnimationTrack& track : clip.tracks) {
		if (track.path == SceneAnimationPath::MorphWeights) {
			(void)track.sampleWeights(sampleTime, morphWeights_);
			continue;
		}
		const std::size_t idx = findJointIndex(track.target);
		if (idx >= joints_.size()) continue;
		glm::dvec4 value {};
		if (!track.sample(sampleTime, value)) continue;
		switch (track.path) {
		case SceneAnimationPath::Translation:
			joints_[idx].translation = glm::dvec3(value);
			break;
		case SceneAnimationPath::Rotation:
			joints_[idx].rotation = normalizeQuat(glm::dquat(value.w, value.x, value.y, value.z));
			break;
		case SceneAnimationPath::Scale:
			joints_[idx].scale = glm::dvec3(value);
			break;
		default:
			break;
		}
	}
}

void RigPose::applyToGraph(SceneGraph& graph) const {
	for (std::size_t i = 0; i < jointIds_.size(); ++i) {
		SceneNode* node = graph.findNode(jointIds_[i]);
		if (auto* transform = dynamic_cast<SceneTransform*>(node)) {
			transform->setPosition(joints_[i].translation);
			transform->setRotation(normalizeQuat(joints_[i].rotation));
			transform->setScale(joints_[i].scale);
		}
	}
}

std::size_t RigPose::findJointIndex(SceneNodeId id) const noexcept {
	for (std::size_t i = 0; i < jointIds_.size(); ++i) {
		if (jointIds_[i] == id) return i;
	}
	return jointIds_.size();
}

// ---------------------------------------------------------------------------
// BoneMask & Pose blending
// ---------------------------------------------------------------------------

BoneMask BoneMask::all(std::size_t jointCount, float weight) {
	BoneMask mask;
	mask.weights.assign(jointCount, std::clamp(weight, 0.0f, 1.0f));
	return mask;
}

BoneMask BoneMask::fromBranch(const SceneSkinNode& skin, SceneNodeId branchRoot,
	float insideWeight, float outsideWeight) {
	const auto& joints = skin.joints();
	BoneMask mask;
	mask.weights.assign(joints.size(), std::clamp(outsideWeight, 0.0f, 1.0f));
	const float inside = std::clamp(insideWeight, 0.0f, 1.0f);
	for (std::size_t i = 0; i < joints.size(); ++i) {
		const SceneNode* cur = joints[i].get();
		while (cur != nullptr) {
			if (cur->id() == branchRoot) {
				mask.weights[i] = inside;
				break;
			}
			cur = cur->parent();
		}
	}
	return mask;
}

float BoneMask::weightAt(std::size_t index) const noexcept {
	if (index >= weights.size()) return 1.0f;
	return std::clamp(weights[index], 0.0f, 1.0f);
}

RigPose blendPoses(const RigPose& base, const RigPose& overlay, float alpha,
	const BoneMask* mask, bool additive, const RigPose* additiveReference) {
	RigPose out = base;
	const float globalAlpha = std::clamp(alpha, 0.0f, 1.0f);
	if (globalAlpha <= 0.0f) return out;

	const std::size_t count = std::min(out.jointCount(), overlay.jointCount());
	for (std::size_t i = 0; i < count; ++i) {
		const float w = globalAlpha * (mask != nullptr ? mask->weightAt(i) : 1.0f);
		if (w <= 0.0f) continue;

		const JointPose& b = base.joint(i);
		const JointPose& o = overlay.joint(i);
		JointPose& dst = out.joint(i);

		if (additive) {
			const JointPose ref = (additiveReference != nullptr && i < additiveReference->jointCount())
				? additiveReference->joint(i) : JointPose {};
			const glm::dvec3 tDelta = o.translation - ref.translation;
			const glm::dquat rDelta = normalizeQuat(o.rotation * glm::inverse(normalizeQuat(ref.rotation)));
			const glm::dvec3 sDelta = o.scale - ref.scale;
			dst.translation = b.translation + tDelta * static_cast<double>(w);
			dst.rotation = normalizeQuat(
				slerpShortest(glm::dquat(1.0, 0.0, 0.0, 0.0), rDelta, static_cast<double>(w)) * b.rotation);
			dst.scale = b.scale + sDelta * static_cast<double>(w);
		} else {
			dst.translation = glm::mix(b.translation, o.translation, static_cast<double>(w));
			dst.rotation = slerpShortest(b.rotation, o.rotation, static_cast<double>(w));
			dst.scale = glm::mix(b.scale, o.scale, static_cast<double>(w));
		}
	}

	const std::size_t morphCount = std::max(out.morphWeights().size(), overlay.morphWeights().size());
	if (morphCount > 0u) {
		out.morphWeights().resize(morphCount, 0.0f);
		for (std::size_t i = 0; i < morphCount; ++i) {
			const float bw = out.morphWeights()[i];
			const float ow = i < overlay.morphWeights().size() ? overlay.morphWeights()[i] : 0.0f;
			if (additive) {
				const float rw = (additiveReference != nullptr && i < additiveReference->morphWeights().size())
					? additiveReference->morphWeights()[i] : 0.0f;
				out.morphWeights()[i] = bw + (ow - rw) * globalAlpha;
			} else {
				out.morphWeights()[i] = bw + (ow - bw) * globalAlpha;
			}
		}
	}
	return out;
}

// ---------------------------------------------------------------------------
// PoseCrossfade
// ---------------------------------------------------------------------------

void PoseCrossfade::start(double durationSeconds, bool smoothstep) noexcept {
	elapsed_ = 0.0;
	duration_ = std::max(durationSeconds, 0.0);
	smoothstep_ = smoothstep;
	active_ = duration_ > 0.0;
}

void PoseCrossfade::advance(double deltaSeconds) noexcept {
	if (!active_) return;
	elapsed_ += std::max(deltaSeconds, 0.0);
	if (elapsed_ >= duration_) {
		elapsed_ = duration_;
		active_ = false;
	}
}

void PoseCrossfade::cancel() noexcept {
	elapsed_ = duration_;
	active_ = false;
}

float PoseCrossfade::weight() const noexcept {
	if (!active_ || duration_ <= 0.0) return 1.0f;
	const double t = std::clamp(elapsed_ / duration_, 0.0, 1.0);
	return static_cast<float>(smoothstep_ ? (t * t * (3.0 - 2.0 * t)) : t);
}

RigPose PoseCrossfade::evaluate(const RigPose& fromPose, const RigPose& toPose,
	const BoneMask* mask) const {
	return blendPoses(fromPose, toPose, weight(), mask, false, nullptr);
}

// ---------------------------------------------------------------------------
// Root-motion extraction
// ---------------------------------------------------------------------------

RootMotionDelta extractRootMotion(RigPose& currentPose, const RigPose& previousPose,
	const RootMotionSettings& settings, bool wrappedLoop, const RigPose* loopEndPose,
	const RigPose* loopStartPose) {
	RootMotionDelta delta;
	const std::size_t idx = settings.rootJointIndex;
	if (idx >= currentPose.jointCount() || idx >= previousPose.jointCount()) return delta;

	const JointPose& cur = currentPose.joint(idx);
	const JointPose& prev = previousPose.joint(idx);

	glm::dvec3 tDelta = cur.translation - prev.translation;
	double yawDelta = wrapAngle(extractYaw(cur.rotation) - extractYaw(prev.rotation));
	if (wrappedLoop && loopEndPose != nullptr && loopStartPose != nullptr
		&& idx < loopEndPose->jointCount() && idx < loopStartPose->jointCount()) {
		const JointPose& endP = loopEndPose->joint(idx);
		const JointPose& startP = loopStartPose->joint(idx);
		tDelta = (endP.translation - prev.translation) + (cur.translation - startP.translation);
		yawDelta = wrapAngle(extractYaw(endP.rotation) - extractYaw(prev.rotation))
			+ wrapAngle(extractYaw(cur.rotation) - extractYaw(startP.rotation));
	}

	if (settings.extractHorizontalTranslation) {
		delta.translationDelta.x = tDelta.x;
		delta.translationDelta.z = tDelta.z;
		if (settings.zeroExtractedOnPose) {
			currentPose.joint(idx).translation.x = 0.0;
			currentPose.joint(idx).translation.z = 0.0;
		}
	}
	if (settings.extractVerticalTranslation) {
		delta.translationDelta.y = tDelta.y;
		if (settings.zeroExtractedOnPose) {
			currentPose.joint(idx).translation.y = 0.0;
		}
	}
	if (settings.extractYawRotation) {
		delta.yawDeltaRadians = yawDelta;
		delta.rotationDelta = glm::angleAxis(yawDelta, glm::dvec3(0.0, 1.0, 0.0));
		if (settings.zeroExtractedOnPose) {
			const double curYaw = extractYaw(currentPose.joint(idx).rotation);
			const glm::dquat removeYaw = glm::angleAxis(-curYaw, glm::dvec3(0.0, 1.0, 0.0));
			currentPose.joint(idx).rotation = normalizeQuat(removeYaw * currentPose.joint(idx).rotation);
		}
	}
	return delta;
}

// ---------------------------------------------------------------------------
// Analytic two-bone IK & Look-At
// ---------------------------------------------------------------------------

bool solveTwoBoneIk(SceneGraph& graph, const TwoBoneIkRequest& request) {
	const float weight = std::clamp(request.weight, 0.0f, 1.0f);
	if (weight <= 0.0f) return true;

	auto* root = dynamic_cast<SceneTransform*>(graph.findNode(request.rootJoint));
	auto* mid = dynamic_cast<SceneTransform*>(graph.findNode(request.midJoint));
	auto* end = dynamic_cast<SceneTransform*>(graph.findNode(request.endJoint));
	if (root == nullptr || mid == nullptr || end == nullptr) return false;

	root->refreshWorldTransform();
	mid->refreshWorldTransform();
	end->refreshWorldTransform();

	const glm::dvec3 rootPos(root->worldMatrix()[3]);
	const glm::dvec3 midPos(mid->worldMatrix()[3]);
	const glm::dvec3 endPos(end->worldMatrix()[3]);

	const glm::dvec3 vRootMid = midPos - rootPos;
	const glm::dvec3 vMidEnd = endPos - midPos;
	const double l1 = glm::length(vRootMid);
	const double l2 = glm::length(vMidEnd);
	if (l1 <= 1e-6 || l2 <= 1e-6) return false;

	const glm::dvec3 toTarget = request.targetWorld - rootPos;
	const double rawDist = glm::length(toTarget);
	if (rawDist <= 1e-6) return false;
	const double minDist = std::fabs(l1 - l2) + 1e-5;
	const double maxDist = (l1 + l2) * std::clamp(request.maxExtensionRatio, 0.1, 1.0);
	const double dist = std::clamp(rawDist, minDist, maxDist);
	const glm::dvec3 targetDir = toTarget / rawDist;

	// Law of cosines for the root shoulder/hip angle and mid elbow/knee interior angle.
	const double cosRoot = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0 * l1 * dist), -1.0, 1.0);
	const double sinRoot = std::sqrt(std::max(0.0, 1.0 - cosRoot * cosRoot));

	glm::dvec3 bendAxis = request.poleWorld - rootPos;
	bendAxis -= targetDir * glm::dot(bendAxis, targetDir);
	if (glm::length(bendAxis) <= 1e-6) {
		bendAxis = vRootMid - targetDir * glm::dot(vRootMid, targetDir);
	}
	if (glm::length(bendAxis) <= 1e-6) {
		bendAxis = glm::cross(targetDir, glm::dvec3(0.0, 1.0, 0.0));
		if (glm::length(bendAxis) <= 1e-6) bendAxis = glm::cross(targetDir, glm::dvec3(1.0, 0.0, 0.0));
	}
	const glm::dvec3 poleDir = glm::normalize(bendAxis);
	const glm::dvec3 newMidPos = rootPos + (targetDir * cosRoot + poleDir * sinRoot) * l1;
	const glm::dvec3 newEndPos = rootPos + targetDir * dist;

	// Rotate root so its limb direction aligns with (newMidPos - rootPos).
	const glm::dquat rootWorldRotOld = extractWorldRotation(*root);
	const glm::dquat rootParentRot = parentWorldRotation(*root);
	const glm::dquat rootDeltaWorld = rotationFromTo(vRootMid, newMidPos - rootPos);
	const glm::dquat rootWorldRotNew = normalizeQuat(rootDeltaWorld * rootWorldRotOld);
	const glm::dquat rootLocalNew = normalizeQuat(glm::inverse(rootParentRot) * rootWorldRotNew);
	root->setRotation(slerpShortest(root->rotation(), rootLocalNew, static_cast<double>(weight)));
	root->refreshWorldTransform();
	mid->refreshWorldTransform();
	end->refreshWorldTransform();

	// Rotate mid so its forearm/shin direction aligns with (newEndPos - actualMidPos).
	const glm::dvec3 curMidPos(mid->worldMatrix()[3]);
	const glm::dvec3 curEndPos(end->worldMatrix()[3]);
	const glm::dquat midWorldRotOld = extractWorldRotation(*mid);
	const glm::dquat midParentRot = parentWorldRotation(*mid);
	const glm::dquat midDeltaWorld = rotationFromTo(curEndPos - curMidPos, newEndPos - curMidPos);
	const glm::dquat midWorldRotNew = normalizeQuat(midDeltaWorld * midWorldRotOld);
	const glm::dquat midLocalNew = normalizeQuat(glm::inverse(midParentRot) * midWorldRotNew);
	mid->setRotation(slerpShortest(mid->rotation(), midLocalNew, static_cast<double>(weight)));
	mid->refreshWorldTransform();
	end->refreshWorldTransform();
	return true;
}

bool solveLookAt(SceneGraph& graph, const LookAtRequest& request) {
	const float weight = std::clamp(request.weight, 0.0f, 1.0f);
	if (weight <= 0.0f) return true;

	auto* joint = dynamic_cast<SceneTransform*>(graph.findNode(request.joint));
	if (joint == nullptr) return false;

	joint->refreshWorldTransform();
	const glm::dmat4 invParent = glm::inverse(parentWorldMatrix(*joint));
	const glm::dvec3 targetParent = glm::dvec3(invParent * glm::dvec4(request.targetWorld, 1.0));
	const glm::dvec3 toTarget = targetParent - joint->position();
	const double dist = glm::length(toTarget);
	if (dist <= 1e-6) return false;

	const glm::dvec3 dir = toTarget / dist;
	const glm::dvec3 fwd = glm::normalize(request.localForward);
	const glm::dvec3 up = glm::normalize(request.localUp);
	const glm::dvec3 right = glm::normalize(glm::cross(up, fwd));
	const glm::dvec3 orthoUp = glm::normalize(glm::cross(fwd, right));

	const double z = glm::dot(dir, fwd);
	const double x = glm::dot(dir, right);
	const double y = glm::dot(dir, orthoUp);

	const double yaw = std::clamp(std::atan2(x, z), -std::fabs(request.maxYawRadians),
		std::fabs(request.maxYawRadians));
	const double horiz = std::sqrt(x * x + z * z);
	const double pitch = std::clamp(std::atan2(y, horiz), -std::fabs(request.maxPitchRadians),
		std::fabs(request.maxPitchRadians));

	const glm::dquat qYaw = glm::angleAxis(yaw, orthoUp);
	const glm::dquat qPitch = glm::angleAxis(-pitch, right);
	const glm::dquat desiredLocal = normalizeQuat(qYaw * qPitch);

	joint->setRotation(slerpShortest(joint->rotation(), desiredLocal, static_cast<double>(weight)));
	joint->refreshWorldTransform();
	return true;
}

} // namespace Scene
} // namespace Lotte
