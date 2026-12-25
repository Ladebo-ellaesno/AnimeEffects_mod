#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QSet>
#include <limits>
#include "core/TimeKeyExpans.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/CmndName.h"
#include "ctrl/bone/bone_GeoBuilder.h"
#include "ctrl/bone/bone_Notifier.h"
#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "core/PoseKey.h"
#include "core/TimeKeyGatherer.h"
#include "ctrl/bone/bone_CreateMode.h"
#include "ctrl/bone/bone_DeleteMode.h"
#include "ctrl/bone/bone_MoveJointMode.h"
#include "ctrl/bone/bone_BindNodesMode.h"
#include "ctrl/bone/bone_InfluenceMode.h"
#include "ctrl/bone/bone_PaintInflMode.h"
#include "ctrl/bone/bone_EraseInflMode.h"
#include "ctrl/bone/bone_InfluenceShapeMode.h"

using namespace core;

namespace ctrl {

namespace {
const char* kBoneAndPoseDataMimeType = "application/x-animeeffects-bone-pose-data";

QJsonObject serializeBone(const Bone2& aBone) {
    QJsonObject object;
    object["WorldX"] = aBone.worldPos().x();
    object["WorldY"] = aBone.worldPos().y();
    object["Rotate"] = aBone.rotate();
    object["Range0X"] = aBone.range(0).x();
    object["Range0Y"] = aBone.range(0).y();
    object["Range1X"] = aBone.range(1).x();
    object["Range1Y"] = aBone.range(1).y();
    object["Shape"] = aBone.shape().serializeToJson();

    QJsonArray children;
    for (const Bone2* child : aBone.children()) {
        children.append(serializeBone(*child));
    }
    object["Children"] = children;
    return object;
}

bool hasNumber(const QJsonObject& aObject, const QString& aName) {
    return aObject[aName].isDouble();
}

bool hasValidPolygon(const QJsonObject& aObject, const QString& aName) {
    const QJsonObject polygon = aObject[aName].toObject();
    const int count = polygon["PolyCount"].toInt(-1);
    const QJsonArray vertices = polygon["Vertices"].toArray();
    if (count < 0 || count != vertices.size()) {
        return false;
    }
    for (const QJsonValue& value : vertices) {
        const QJsonObject vertex = value.toObject();
        if (!hasNumber(vertex, "X") || !hasNumber(vertex, "Y")) {
            return false;
        }
    }
    return true;
}

bool hasValidShape(const QJsonObject& aShape) {
    static const char* kNumberFields[] = {
        "SegmentStartX", "SegmentStartY", "SegmentDirX", "SegmentDirY", "UnitX", "UnitY", "DirAngle", "Length",
        "Radius0X", "Radius0Y", "Radius1X", "Radius1Y", "RootBendAngle0", "RootBendAngle1", "TailBendRange0",
        "TailBendRange1", "BoundingLeft", "BoundingTop", "BoundingWidth", "BoundingHeight"
    };
    for (const char* field : kNumberFields) {
        if (!hasNumber(aShape, field)) {
            return false;
        }
    }
    return aShape["Valid"].isBool() && hasValidPolygon(aShape, "Polygon") &&
        aShape["CustomInfluence"].isBool() && hasValidPolygon(aShape, "LocalInfluencePolygon");
}

Bone2* deserializeBone(const QJsonObject& aObject, Bone2* aParent, int& aBoneCount, int aDepth = 0) {
    if (aDepth > 128 || !hasNumber(aObject, "WorldX") || !hasNumber(aObject, "WorldY") ||
        !hasNumber(aObject, "Rotate") || !hasNumber(aObject, "Range0X") || !hasNumber(aObject, "Range0Y") ||
        !hasNumber(aObject, "Range1X") || !hasNumber(aObject, "Range1Y") ||
        !hasValidShape(aObject["Shape"].toObject()) ||
        !aObject["Children"].isArray()) {
        return nullptr;
    }

    auto bone = new Bone2();
    bone->setRotate(aObject["Rotate"].toDouble());
    bone->setWorldPos(QVector2D(aObject["WorldX"].toDouble(), aObject["WorldY"].toDouble()), aParent);
    bone->setRange(0, QVector2D(aObject["Range0X"].toDouble(), aObject["Range0Y"].toDouble()));
    bone->setRange(1, QVector2D(aObject["Range1X"].toDouble(), aObject["Range1Y"].toDouble()));
    QJsonObject shapeJson;
    shapeJson["Shape"] = aObject["Shape"].toObject();
    BoneShape shape;
    shape.deserializeFromJson(shapeJson);
    bone->setShape(shape);
    bone->updateWorldTransform();
    ++aBoneCount;

    for (const QJsonValue& value : aObject["Children"].toArray()) {
        if (!value.isObject()) {
            delete bone;
            return nullptr;
        }
        Bone2* child = deserializeBone(value.toObject(), bone, aBoneCount, aDepth + 1);
        if (!child) {
            delete bone;
            return nullptr;
        }
        bone->children().pushBack(child);
    }
    bone->updateWorldTransform();
    return bone;
}

void serializePoseRotations(const Bone2& aBone, QJsonArray& aRotations) {
    aRotations.append(aBone.rotate());
    for (const Bone2* child : aBone.children()) {
        serializePoseRotations(*child, aRotations);
    }
}

bool applyPoseRotations(Bone2& aBone, const QJsonArray& aRotations, int& aIndex) {
    if (aIndex >= aRotations.size() || !aRotations[aIndex].isDouble()) {
        return false;
    }
    aBone.setRotate(aRotations[aIndex++].toDouble());
    for (Bone2* child : aBone.children()) {
        if (!applyPoseRotations(*child, aRotations, aIndex)) {
            return false;
        }
    }
    aBone.updateWorldTransform();
    return true;
}

bool readPoseEasing(const QJsonObject& aObject, util::Easing::Param& aEasing) {
    if (!aObject["eType"].isString() || !aObject["eRange"].isString() || !aObject["eWeight"].isDouble()) {
        return false;
    }
    const QString typeName = aObject["eType"].toString();
    const QString rangeName = aObject["eRange"].toString();
    aEasing.type = util::Easing::easingToEnum(typeName);
    aEasing.range = util::Easing::rangeToEnum(rangeName);
    aEasing.weight = aObject["eWeight"].toDouble();
    return util::Easing::getTypeName(aEasing.type) == typeName &&
        util::Easing::getRangeName(aEasing.range) == rangeName && aEasing.isValidParam();
}
}

BoneEditor::BoneEditor(Project& aProject, GraphicStyle& aStyle, UILogger& aUILogger):
    mProject(aProject), mGraphicStyle(aStyle), mUILogger(aUILogger), mParam(), mCurrent(), mTarget(), mKeyOwner() {}

BoneEditor::~BoneEditor() { finalize(); }

bool BoneEditor::setTarget(core::ObjectNode* aTarget) {
    finalize();

    if (!aTarget || !aTarget->timeLine())
        return false;

    mTarget.node = aTarget;
    QString message;
    resetCurrentTarget(&message);

    if (!message.isEmpty()) {
        mUILogger.pushLog(UILog::tr("Bone Editor : ") + message, UILogType_Warn);
    }

    return mTarget && mKeyOwner;
}

void BoneEditor::updateParam(const BoneParam& aParam) {
    const BoneParam prev = mParam;
    mParam = aParam;

    if (prev.mode != mParam.mode) {
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool BoneEditor::copyBoneAndPoseData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select an object before copying bones and poses."), UILogType_Info);
        return false;
    }

    TimeLine& line = *mTarget->timeLine();
    const int currentFrame = mProject.animator().currentFrame().get();
    auto boneKey = static_cast<BoneKey*>(
        TimeKeyGatherer::findLastKey(line.map(TimeKeyType_Bone), Frame(currentFrame))
    );
    if (!boneKey) {
        mUILogger.pushLog(UILog::tr("There is no active bone key to copy."), UILogType_Info);
        return false;
    }

    QJsonObject package;
    package["Version"] = 1;
    QJsonArray bones;
    int boneCount = 0;
    for (const Bone2* bone : boneKey->data().topBones()) {
        bones.append(serializeBone(*bone));
        Bone2::ConstIterator itr(bone);
        while (itr.hasNext()) {
            itr.next();
            ++boneCount;
        }
    }
    if (boneCount == 0) {
        mUILogger.pushLog(UILog::tr("The active bone key has no bones to copy."), UILogType_Info);
        return false;
    }
    package["Bones"] = bones;

    QJsonArray poses;
    for (TimeKey* child : boneKey->children()) {
        if (child->type() != TimeKeyType_Pose) {
            continue;
        }
        auto poseKey = static_cast<PoseKey*>(child);
        QJsonArray rotations;
        int poseBoneCount = 0;
        for (const Bone2* topBone : poseKey->data().topBones()) {
            serializePoseRotations(*topBone, rotations);
            Bone2::ConstIterator itr(topBone);
            while (itr.hasNext()) {
                itr.next();
                ++poseBoneCount;
            }
        }
        if (poseBoneCount != boneCount) {
            mUILogger.pushLog(UILog::tr("A dependent pose key does not match the bone hierarchy."), UILogType_Warn);
            return false;
        }

        QJsonObject pose;
        pose["FrameOffset"] = poseKey->frame() - boneKey->frame();
        pose["eType"] = util::Easing::getTypeName(poseKey->data().easing().type);
        pose["eRange"] = util::Easing::getRangeName(poseKey->data().easing().range);
        pose["eWeight"] = poseKey->data().easing().weight;
        pose["Rotations"] = rotations;
        poses.append(pose);
    }
    package["Poses"] = poses;

    auto mimeData = new QMimeData();
    mimeData->setData(kBoneAndPoseDataMimeType, QJsonDocument(package).toJson());
    QGuiApplication::clipboard()->setMimeData(mimeData);
    mUILogger.pushLog(
        UILog::tr("Bone hierarchy and %1 dependent pose key(s) copied.").arg(poses.size()), UILogType_Info
    );
    return true;
}

bool BoneEditor::pasteBoneAndPoseData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select an object before pasting bones and poses."), UILogType_Info);
        return false;
    }

    const QMimeData* mimeData = QGuiApplication::clipboard()->mimeData();
    if (!mimeData->hasFormat(kBoneAndPoseDataMimeType)) {
        mUILogger.pushLog(UILog::tr("The clipboard does not contain bone and pose data."), UILogType_Info);
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(mimeData->data(kBoneAndPoseDataMimeType));
    if (!document.isObject() || document.object()["Version"].toInt() != 1) {
        mUILogger.pushLog(UILog::tr("The clipboard bone and pose data is invalid."), UILogType_Warn);
        return false;
    }

    const QJsonObject package = document.object();
    if (!package["Bones"].isArray() || !package["Poses"].isArray() || package["Bones"].toArray().isEmpty()) {
        mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
        return false;
    }

    auto newBoneKey = new BoneKey();
    int boneCount = 0;
    for (const QJsonValue& value : package["Bones"].toArray()) {
        if (!value.isObject()) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
            return false;
        }
        Bone2* bone = deserializeBone(value.toObject(), nullptr, boneCount);
        if (!bone) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
            return false;
        }
        newBoneKey->data().topBones().push_back(bone);
    }

    struct PoseEntry {
        int frame;
        util::Easing::Param easing;
        QJsonArray rotations;
    };
    QVector<PoseEntry> poseEntries;
    QSet<int> poseFrames;
    const int currentFrame = mProject.animator().currentFrame().get();
    const QJsonArray poses = package["Poses"].toArray();
    for (const QJsonValue& value : poses) {
        const QJsonObject poseObject = value.toObject();
        if (!poseObject["FrameOffset"].isDouble() ||
            poseObject["FrameOffset"].toDouble() != poseObject["FrameOffset"].toInt()) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("A dependent pose key in the clipboard is invalid."), UILogType_Warn);
            return false;
        }
        PoseEntry entry;
        entry.frame = poseObject["FrameOffset"].toInt();
        entry.rotations = poseObject["Rotations"].toArray();
        if (entry.rotations.size() != boneCount || !readPoseEasing(poseObject, entry.easing)) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("A dependent pose key in the clipboard is invalid."), UILogType_Warn);
            return false;
        }
        for (const QJsonValue& rotation : entry.rotations) {
            if (!rotation.isDouble()) {
                delete newBoneKey;
                mUILogger.pushLog(UILog::tr("A dependent pose key in the clipboard is invalid."), UILogType_Warn);
                return false;
            }
        }
        const qint64 targetFrame = static_cast<qint64>(currentFrame) + entry.frame;
        if (targetFrame < 0 || targetFrame > std::numeric_limits<int>::max() ||
            poseFrames.contains(static_cast<int>(targetFrame))) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("The paste would create an invalid or duplicate pose frame."), UILogType_Warn);
            return false;
        }
        entry.frame = static_cast<int>(targetFrame);
        poseFrames.insert(entry.frame);
        poseEntries.push_back(entry);
    }

    TimeLine& line = *mTarget->timeLine();
    if (line.map(TimeKeyType_Bone).contains(currentFrame)) {
        delete newBoneKey;
        mUILogger.pushLog(UILog::tr("A bone key already exists at the current frame."), UILogType_Warn);
        return false;
    }
    for (const PoseEntry& entry : poseEntries) {
        if (line.map(TimeKeyType_Pose).contains(entry.frame)) {
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("A pose key already exists at a destination frame."), UILogType_Warn);
            return false;
        }
    }

    newBoneKey->setFrame(currentFrame);
    QVector<PoseKey*> newPoseKeys;
    for (const PoseEntry& entry : poseEntries) {
        auto poseKey = new PoseKey();
        poseKey->setFrame(entry.frame);
        poseKey->data().createBonesBy(*newBoneKey);
        poseKey->data().easing() = entry.easing;
        int rotationIndex = 0;
        for (Bone2* topBone : poseKey->data().topBones()) {
            if (!applyPoseRotations(*topBone, entry.rotations, rotationIndex)) {
                delete poseKey;
                qDeleteAll(newPoseKeys);
                delete newBoneKey;
                mUILogger.pushLog(UILog::tr("A dependent pose key could not be reconstructed."), UILogType_Warn);
                return false;
            }
        }
        if (rotationIndex != entry.rotations.size()) {
            delete poseKey;
            qDeleteAll(newPoseKeys);
            delete newBoneKey;
            mUILogger.pushLog(UILog::tr("A dependent pose key could not be reconstructed."), UILogType_Warn);
            return false;
        }
        newPoseKeys.push_back(poseKey);
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("Paste bones and poses"));
    macro.grabListener(new bone::Notifier(mProject, *mTarget.node, *newBoneKey, TimeLineEvent::Type_PushKey));
    stack.push(new cmnd::GrabNewObject<BoneKey>(newBoneKey));
    stack.push(line.createPusher(TimeKeyType_Bone, currentFrame, newBoneKey));
    for (PoseKey* poseKey : newPoseKeys) {
        stack.push(new cmnd::GrabNewObject<PoseKey>(poseKey));
        stack.push(line.createPusher(TimeKeyType_Pose, poseKey->frame(), poseKey));
        stack.push(new cmnd::PushBackTree<TimeKey>(&newBoneKey->children(), poseKey));
    }

    mUILogger.pushLog(
        UILog::tr("Bones and %1 pose key(s) pasted. External node bindings were omitted; influences were rebuilt.")
            .arg(newPoseKeys.size()),
        UILogType_Info
    );
    return true;
}

bool BoneEditor::updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) {
    if (mCurrent) {
        return mCurrent->updateCursor(aCamera, aCursor);
    }
    return false;
}

void BoneEditor::updateEvent(EventType) { resetCurrentTarget(); }

void BoneEditor::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
#if 0
    if (mKeyOwner.key)
    {
        bone::GeoBuilder builder(mKeyOwner.key->data().topBones());


        const QColor color[4] = {
            QColor(255, 0, 0, 255),
            QColor(0, 255, 0, 255),
            QColor(0, 0, 255, 255),
            QColor(0, 0,   0, 255) };
        int colorIndex = 0;

        for (auto& infl : builder.influence())
        {
            QPolygonF drawInfl = infl;
            for (int i = 0; i < drawInfl.count(); ++i)
            {
                drawInfl[i] = aInfo.camera.toScreenPos(drawInfl[i]);
            }

            const QBrush brush(color[colorIndex]);
            aPainter.setBrush(brush);
            aPainter.setPen(QPen(brush, 2, Qt::SolidLine));

            //if (colorIndex == 2) qDebug() << drawInfl;
            aPainter.drawPolyline(drawInfl);
            colorIndex = (colorIndex + 1) % 4;
        }
    }
#endif

    if (mCurrent) {
        return mCurrent->renderQt(aInfo, aPainter);
    }
}

void BoneEditor::finalize() {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();
    mTarget.clear();
}

void BoneEditor::resetCurrentTarget(QString* aMessage) {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();

    // read srt matrix
    if (mTarget) {
        XC_PTR_ASSERT(mTarget->timeLine());

        bool success = false;
        mTarget.mtx = mTarget->timeLine()->current().srt().worldCSRTMatrix();
        mTarget.invMtx = mTarget.mtx.inverted(&success);
        if (!success) {
            mTarget.node = nullptr;
            if (aMessage) {
                *aMessage = UILog::tr("An object with invalid pose was given.");
            }
        }
    }

    if (mTarget) {
        initializeKey(*mTarget->timeLine());
        createMode();
    }
}

void BoneEditor::createMode() {
    mCurrent.reset();

    if (!mTarget || !mKeyOwner.key)
        return;

    switch (mParam.mode) {
    case BoneEditMode_Create:
        mCurrent.reset(new bone::CreateMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_Delete:
        mCurrent.reset(new bone::DeleteMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_MoveJoint:
        mCurrent.reset(new bone::MoveJointMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_BindNodes:
        mCurrent.reset(new bone::BindNodesMode(mProject, mTarget, mKeyOwner, mGraphicStyle));
        break;

    case BoneEditMode_Influence:
        mCurrent.reset(new bone::InfluenceMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_PaintInfl:
        mCurrent.reset(new bone::PaintInflMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_EraseInfl:
        mCurrent.reset(new bone::EraseInflMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_InfluenceShape:
        mCurrent.reset(new bone::InfluenceShapeMode(mProject, mTarget, mKeyOwner, false));
        break;

    case BoneEditMode_AutomaticInfluence:
        mCurrent.reset(new bone::InfluenceShapeMode(mProject, mTarget, mKeyOwner, true));
        break;

    default:
        break;
    }
    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

void BoneEditor::initializeKey(TimeLine& aLine) {
    const TimeLine::MapType& map = aLine.map(TimeKeyType_Bone);
    const int frame = mProject.animator().currentFrame().get();
    const bool structuralEdit = mParam.mode == BoneEditMode_Create || mParam.mode == BoneEditMode_Delete;

    if (map.contains(frame)) {
        mKeyOwner.key = static_cast<BoneKey*>(map.value(frame));
        XC_PTR_ASSERT(mKeyOwner.key);
        mKeyOwner.ownsKey = false;
    } else if (structuralEdit) {
        mKeyOwner.key = new BoneKey();
        mKeyOwner.ownsKey = true;
    } else {
        auto itr = map.upperBound(frame);
        if (itr != map.begin()) {
            --itr;
            mKeyOwner.key = static_cast<BoneKey*>(itr.value());
            XC_PTR_ASSERT(mKeyOwner.key);
            mKeyOwner.ownsKey = false;
        }
    }
}

} // namespace ctrl
