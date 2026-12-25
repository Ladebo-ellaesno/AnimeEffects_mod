#include <cmath>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <limits>
#include "core/TimeKeyExpans.h"
#include "core/ObjectNodeUtil.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"
#include "cmnd/ScopedMacro.h"
#include "cmnd/BasicCommands.h"
#include "ctrl/bone/bone_Renderer.h"
#include "ctrl/pose/pose_RotateBones.h"
#include "ctrl/pose/pose_TransBoneMode.h"
#include "ctrl/pose/pose_DrawBoneMode.h"
#include "ctrl/pose/pose_ErasePoseMode.h"

using namespace core;

namespace ctrl {
namespace {
const char* kPoseMimeType = "application/x-animeeffects-pose-rotations";

QJsonObject serializeTopology(const Bone2& aBone) {
    QJsonObject result;
    QJsonArray children;
    for (const Bone2* child : aBone.children()) {
        children.append(serializeTopology(*child));
    }
    result["Children"] = children;
    return result;
}

bool matchesTopology(const Bone2& aBone, const QJsonObject& aTopology) {
    const QJsonArray children = aTopology["Children"].toArray();
    if (!aTopology["Children"].isArray() || children.size() != static_cast<int>(aBone.children().size())) {
        return false;
    }
    for (int i = 0; i < children.size(); ++i) {
        if (!children[i].isObject() ||
            !matchesTopology(**aBone.children().at(i), children[i].toObject())) {
            return false;
        }
    }
    return true;
}

void appendRotations(const Bone2& aBone, QJsonArray& aRotations) {
    aRotations.append(aBone.rotate());
    for (const Bone2* child : aBone.children()) {
        appendRotations(*child, aRotations);
    }
}

void flattenRotations(const QJsonArray& aRotations, QVector<float>& aValues, bool& aValid) {
    for (const QJsonValue& value : aRotations) {
        if (!value.isDouble() || !std::isfinite(value.toDouble()) ||
            std::abs(value.toDouble()) > std::numeric_limits<float>::max()) {
            aValid = false;
            return;
        }
        aValues.push_back(static_cast<float>(value.toDouble()));
    }
}

void appendTopologies(const QList<Bone2*>& aRoots, QJsonArray& aTopologies) {
    for (const Bone2* root : aRoots) {
        aTopologies.append(serializeTopology(*root));
    }
}

bool matchesTopologies(const QList<Bone2*>& aRoots, const QJsonArray& aTopologies) {
    if (aRoots.size() != aTopologies.size()) {
        return false;
    }
    for (int i = 0; i < aRoots.size(); ++i) {
        if (!aTopologies[i].isObject() || !matchesTopology(*aRoots[i], aTopologies[i].toObject())) {
            return false;
        }
    }
    return true;
}

void appendAllRotations(const QList<Bone2*>& aRoots, QJsonArray& aRotations) {
    for (const Bone2* root : aRoots) {
        appendRotations(*root, aRotations);
    }
}
}

PoseEditor::PoseEditor(Project& aProject, UILogger& aUILogger):
    mProject(aProject), mUILogger(aUILogger), mParam(), mTarget(), mKeyOwner(), mCurrent() {}

PoseEditor::~PoseEditor() { finalize(); }

bool PoseEditor::setTarget(core::ObjectNode* aTarget) {
    finalize();

    if (!aTarget || !aTarget->timeLine())
        return false;

    mTarget.node = aTarget;
    QString message;
    resetCurrentTarget(&message);

    if (!message.isEmpty()) {
        mUILogger.pushLog(UILog::tr("Pose Editor : ") + message, UILogType_Warn);
    }

    return mTarget && mKeyOwner;
}

void PoseEditor::updateParam(const PoseParam& aParam) {
    const PoseParam prev = mParam;
    mParam = aParam;

    if (prev.mode != mParam.mode) {
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool PoseEditor::copyPose() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select a layer before copying a pose."), UILogType_Info);
        return false;
    }
    const int frame = mProject.animator().currentFrame().get();
    const TimeLine::MapType& poseMap = mTarget->timeLine()->map(TimeKeyType_Pose);
    if (!poseMap.contains(frame)) {
        mUILogger.pushLog(UILog::tr("There is no pose key at the current frame to copy."), UILogType_Info);
        return false;
    }
    const auto* key = static_cast<const PoseKey*>(poseMap.value(frame));
    QJsonObject package;
    package["Version"] = 1;
    QJsonArray topologies;
    appendTopologies(key->data().topBones(), topologies);
    package["Hierarchy"] = topologies;
    QJsonArray rotations;
    appendAllRotations(key->data().topBones(), rotations);
    package["Rotations"] = rotations;

    auto mimeData = new QMimeData();
    mimeData->setData(kPoseMimeType, QJsonDocument(package).toJson());
    QGuiApplication::clipboard()->setMimeData(mimeData);
    mUILogger.pushLog(UILog::tr("Pose rotations copied."), UILogType_Info);
    return true;
}

bool PoseEditor::pastePose() {
    if (!mTarget || !mTarget->timeLine() || !mKeyOwner.key || !mKeyOwner.parent) {
        mUILogger.pushLog(UILog::tr("Select a layer with bones before pasting a pose."), UILogType_Info);
        return false;
    }
    const QMimeData* mimeData = QGuiApplication::clipboard()->mimeData();
    if (!mimeData->hasFormat(kPoseMimeType)) {
        mUILogger.pushLog(UILog::tr("The clipboard does not contain pose rotations."), UILogType_Info);
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(mimeData->data(kPoseMimeType));
    if (!document.isObject() || document.object()["Version"].toInt() != 1) {
        mUILogger.pushLog(UILog::tr("The clipboard pose data is invalid."), UILogType_Warn);
        return false;
    }
    const QJsonObject package = document.object();
    if (!package["Hierarchy"].isArray() || package["Hierarchy"].toArray().isEmpty() ||
        !matchesTopologies(mKeyOwner.key->data().topBones(), package["Hierarchy"].toArray())) {
        mUILogger.pushLog(
            UILog::tr("The pose cannot be applied because the bone hierarchy does not match."), UILogType_Warn
        );
        return false;
    }

    QVector<float> rotations;
    bool validRotations = true;
    flattenRotations(package["Rotations"].toArray(), rotations, validRotations);
    QJsonArray expectedRotations;
    appendAllRotations(mKeyOwner.key->data().topBones(), expectedRotations);
    if (!validRotations || rotations.isEmpty() || rotations.size() != expectedRotations.size()) {
        mUILogger.pushLog(UILog::tr("The clipboard pose rotations are invalid."), UILogType_Warn);
        return false;
    }

    const int frame = mProject.animator().currentFrame().get();
    cmnd::Stack& stack = mProject.commandStack();
    const bool newKey = mKeyOwner.owns();
    cmnd::ScopedMacro macro(stack, CmndName::tr("Paste pose"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(newKey ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(*mTarget.node, TimeKeyType_Pose, frame);
    macro.grabListener(notifier);
    if (newKey) {
        mKeyOwner.pushOwnsKey(stack, *mTarget->timeLine(), frame);
    }
    stack.push(new pose::RotateAllBones(mKeyOwner.key->data().topBones(), rotations));
    mUILogger.pushLog(UILog::tr("Pose rotations pasted."), UILogType_Info);
    return true;
}

bool PoseEditor::updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) {
    if (mCurrent) {
        return mCurrent->updateCursor(aCamera, aCursor);
    }
    return false;
}

void PoseEditor::updateEvent(EventType) { resetCurrentTarget(); }

void PoseEditor::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    if (mTarget && mKeyOwner.key && mCurrent) {
        mCurrent->renderQt(aInfo, aPainter);
    }
}

void PoseEditor::finalize() {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();
    mTarget.clear();
}

void PoseEditor::resetCurrentTarget(QString* aMessage) {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();

    // read srt matrix
    if (mTarget) {
        XC_PTR_ASSERT(mTarget->timeLine());
        auto& current = mTarget->timeLine()->current();

        bool success = false;

        if (current.bone().isAffectedByBinding()) {
            mTarget.mtx = current.bone().worldCSRTMatrix();
        } else {
            mTarget.mtx = current.srt().worldCSRTMatrix();
        }

        mTarget.invMtx = mTarget.mtx.inverted(&success);
        if (!success) {
            mTarget.node = nullptr;
            if (aMessage) {
                *aMessage = UILog::tr("An object with invalid posture was given.");
            }
        }
    }

    if (mTarget) {
        if (initializeKey(*mTarget->timeLine())) {
            switch (mParam.mode) {
            case PoseEditMode_Move:
                mCurrent.reset(new pose::TransBoneMode(mProject, mTarget, mKeyOwner));
                break;

            case PoseEditMode_Draw:
                mCurrent.reset(new pose::DrawBoneMode(mProject, mTarget, mKeyOwner));
                break;

            case PoseEditMode_Erase:
                mCurrent.reset(new pose::ErasePoseMode(mProject, mTarget, mKeyOwner));
                break;

            default:
                break;
            }
            if (mCurrent) {
                mCurrent->updateParam(mParam);
            }
        } else {
            if (aMessage) {
                *aMessage = UILog::tr("There is no parent bone key.");
            }
        }
    }
}

bool PoseEditor::initializeKey(TimeLine& aLine) {
    const TimeLine::MapType& map = aLine.map(TimeKeyType_Pose);
    TimeKeyExpans& current = aLine.current();
    const int frame = mProject.animator().currentFrame().get();

    if (map.contains(frame)) {
        // a key is exists
        mKeyOwner.key = static_cast<PoseKey*>(map.value(frame));
        XC_PTR_ASSERT(mKeyOwner.key);
        mKeyOwner.ownsKey = false;
        mKeyOwner.parent = mKeyOwner.key->parent();
        return true;
    } else if (current.bone().areaKey()) {
        // create new key
        mKeyOwner.key = new PoseKey();
        mKeyOwner.ownsKey = true;
        mKeyOwner.parent = current.bone().areaKey();

        if (current.bone().areaKey() == current.poseParent()) {
            // copy blended pose
            mKeyOwner.key->data() = current.pose();
        } else {
            // create from original bones
            mKeyOwner.key->data().createBonesBy(*current.bone().areaKey());
        }
        util::Easing::Param aParam;
        aParam.range = util::Easing::rangeToEnum(QString());
        aParam.type = util::Easing::easingToEnum(QString());
        mKeyOwner.key->data().easing() = aParam;
        return true;
    }

    return false;
}

} // namespace ctrl
