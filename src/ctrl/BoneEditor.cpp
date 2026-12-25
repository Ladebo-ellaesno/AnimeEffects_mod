#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QVector3D>
#include <cmath>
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
#include "ctrl/bone/bone_PushNewTopPoses.h"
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
const char* kBonesMimeType = "application/x-animeeffects-bones";

QJsonObject serializeBone(const Bone2& aBone) {
    QJsonObject object;
    object["WorldX"] = aBone.worldPos().x();
    object["WorldY"] = aBone.worldPos().y();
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
    const QJsonValue value = aObject[aName];
    return value.isDouble() && std::isfinite(value.toDouble()) &&
        std::abs(value.toDouble()) <= std::numeric_limits<float>::max();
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
        !hasNumber(aObject, "Range0X") || !hasNumber(aObject, "Range0Y") ||
        !hasNumber(aObject, "Range1X") || !hasNumber(aObject, "Range1Y") ||
        !hasValidShape(aObject["Shape"].toObject()) ||
        !aObject["Children"].isArray()) {
        return nullptr;
    }

    auto bone = new Bone2();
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

bool BoneEditor::copyBones() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select an object before copying bones."), UILogType_Info);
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
    package["Version"] = 2;
    QJsonArray bones;
    for (const Bone2* bone : boneKey->data().topBones()) {
        QJsonObject root = serializeBone(*bone);
        const QVector3D canvasPosition = mTarget.mtx * QVector3D(bone->worldPos());
        root["CanvasX"] = canvasPosition.x();
        root["CanvasY"] = canvasPosition.y();
        bones.append(root);
    }
    if (bones.isEmpty()) {
        mUILogger.pushLog(UILog::tr("The active bone key has no bones to copy."), UILogType_Info);
        return false;
    }
    package["Bones"] = bones;

    auto mimeData = new QMimeData();
    mimeData->setData(kBonesMimeType, QJsonDocument(package).toJson());
    QGuiApplication::clipboard()->setMimeData(mimeData);
    mUILogger.pushLog(UILog::tr("Bone hierarchy and influence ranges copied."), UILogType_Info);
    return true;
}

bool BoneEditor::pasteBones() {
    if (!mTarget || !mTarget->timeLine() || !mKeyOwner.key) {
        mUILogger.pushLog(UILog::tr("Select an object before pasting bones."), UILogType_Info);
        return false;
    }

    const QMimeData* mimeData = QGuiApplication::clipboard()->mimeData();
    if (!mimeData->hasFormat(kBonesMimeType)) {
        mUILogger.pushLog(UILog::tr("The clipboard does not contain bone data."), UILogType_Info);
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(mimeData->data(kBonesMimeType));
    if (!document.isObject() || document.object()["Version"].toInt() != 2) {
        mUILogger.pushLog(UILog::tr("The clipboard bone data is invalid."), UILogType_Warn);
        return false;
    }

    const QJsonObject package = document.object();
    if (!package["Bones"].isArray() || package["Bones"].toArray().isEmpty()) {
        mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
        return false;
    }

    int boneCount = 0;
    QVector<Bone2*> pastedRoots;
    for (const QJsonValue& value : package["Bones"].toArray()) {
        if (!value.isObject() || !hasNumber(value.toObject(), "CanvasX") || !hasNumber(value.toObject(), "CanvasY")) {
            qDeleteAll(pastedRoots);
            mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
            return false;
        }
        const QJsonObject boneObject = value.toObject();
        const QVector3D targetPosition =
            mTarget.invMtx * QVector3D(boneObject["CanvasX"].toDouble(), boneObject["CanvasY"].toDouble(), 0.0f);
        Bone2* bone = deserializeBone(boneObject, nullptr, boneCount);
        if (!bone) {
            qDeleteAll(pastedRoots);
            mUILogger.pushLog(UILog::tr("The clipboard bone hierarchy is invalid."), UILogType_Warn);
            return false;
        }
        bone->setWorldPos(targetPosition.toVector2D(), nullptr);
        bone->updateWorldTransform();
        pastedRoots.push_back(bone);
    }

    const int currentFrame = mProject.animator().currentFrame().get();
    cmnd::Stack& stack = mProject.commandStack();
    const bool newKey = mKeyOwner.owns();
    cmnd::ScopedMacro macro(stack, CmndName::tr("Paste bones"));
    macro.grabListener(new bone::Notifier(
        mProject, *mTarget.node, *mKeyOwner.key,
        newKey ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue
    ));
    if (newKey) {
        mKeyOwner.pushOwnsKey(stack, *mTarget->timeLine(), currentFrame);
    }
    for (Bone2* root : pastedRoots) {
        stack.push(new cmnd::GrabNewObject<Bone2>(root));
        stack.push(new cmnd::PushBackList<Bone2*>(&mKeyOwner.key->data().topBones(), root));
        stack.push(new bone::PushNewTopPoses(mKeyOwner.key, root));
    }

    mUILogger.pushLog(UILog::tr("Bones pasted; influence maps are being rebuilt for this layer."), UILogType_Info);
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
