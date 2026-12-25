#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "ctrl/TimeLineUtil.h"
#include "core/FFDKey.h"
#include "core/ImageKey.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyGatherer.h"
#include "core/ObjectNodeUtil.h"
#include "ctrl/MeshEditor.h"
#include "ctrl/CmndName.h"
#include "gl/Global.h"
#include "ctrl/mesh/mesh_CreateMode.h"
#include "ctrl/mesh/mesh_DeleteMode.h"
#include "ctrl/mesh/mesh_Notifier.h"
#include "ctrl/mesh/mesh_SplitMode.h"

using namespace core;

namespace ctrl {

namespace {
const char* kMeshDataMimeType = "application/x-animeeffects-mesh-data";
const char* kMeshAndFFDDataMimeType = "application/x-animeeffects-mesh-ffd-data";

class CurrentGLContext {
public:
    CurrentGLContext() { gl::Global::makeCurrent(); }
    ~CurrentGLContext() { gl::Global::doneCurrent(); }
};

bool hasSameMeshShape(const MeshKey::Data& aLeft, const MeshKey::Data& aRight) {
    if (aLeft.vertexCount() != aRight.vertexCount() || aLeft.indexCount() != aRight.indexCount()) {
        return false;
    }

    for (int i = 0; i < aLeft.vertexCount(); ++i) {
        const gl::Vector3& left = aLeft.positions()[i];
        const gl::Vector3& right = aRight.positions()[i];
        if (left.x != right.x || left.y != right.y || left.z != right.z) {
            return false;
        }
    }

    for (GLsizei i = 0; i < aLeft.indexCount(); ++i) {
        if (aLeft.indices()[i] != aRight.indices()[i]) {
            return false;
        }
    }
    return true;
}

bool hasSameMeshGeometry(const MeshKey::Data& aLeft, const MeshKey::Data& aRight) {
    return aLeft.originOffset() == aRight.originOffset() && hasSameMeshShape(aLeft, aRight);
}

bool hasValidMeshDataObject(const QJsonObject& aMesh) {
    const int vertexCount = aMesh["VertexCount"].toInt(-1);
    const int edgeCount = aMesh["EdgeCount"].toInt(-1);
    const int faceCount = aMesh["FaceCount"].toInt(-1);
    const QJsonArray vertices = aMesh["Vertices"].toArray();
    const QJsonArray edges = aMesh["Edges"].toArray();
    const QJsonArray faces = aMesh["Faces"].toArray();
    if (vertexCount < 3 || edgeCount < 3 || faceCount < 1 || vertices.size() != vertexCount ||
        edges.size() != edgeCount || faces.size() != faceCount || !aMesh["OriginOffsetX"].isDouble() ||
        !aMesh["OriginOffsetY"].isDouble()) {
        return false;
    }

    for (const QJsonValue& value : vertices) {
        const QJsonObject vertex = value.toObject();
        if (!vertex["X"].isDouble() || !vertex["Y"].isDouble()) {
            return false;
        }
    }
    for (const QJsonValue& value : edges) {
        const QJsonObject edge = value.toObject();
        const int v0 = edge["edgeVtx0"].toInt(-1);
        const int v1 = edge["edgeVtx1"].toInt(-1);
        if (v0 < 0 || v0 >= vertexCount || v1 < 0 || v1 >= vertexCount || v0 == v1) {
            return false;
        }
    }
    for (const QJsonValue& value : faces) {
        const QJsonObject face = value.toObject();
        const int e0 = face["faceEdge0"].toInt(-1);
        const int e1 = face["faceEdge1"].toInt(-1);
        const int e2 = face["faceEdge2"].toInt(-1);
        if (e0 < 0 || e0 >= edgeCount || e1 < 0 || e1 >= edgeCount || e2 < 0 || e2 >= edgeCount) {
            return false;
        }
    }
    return true;
}

bool readFFDData(const QJsonObject& aObject, int aVertexCount, int& aFrameOffset, FFDKey::Data& aData) {
    const QJsonObject ffdJson = aObject["FFD"].toObject();
    const int vertexCount = ffdJson["VertexCount"].toInt(-1);
    const QJsonArray positions = ffdJson["Positions"].toArray();
    if (!aObject["FrameOffset"].isDouble() ||
        aObject["FrameOffset"].toDouble() != aObject["FrameOffset"].toInt() ||
        vertexCount != aVertexCount || positions.size() != vertexCount ||
        !aObject["eType"].isString() || !aObject["eRange"].isString() || !aObject["eWeight"].isDouble()) {
        return false;
    }

    const QString easingType = aObject["eType"].toString();
    const QString easingRange = aObject["eRange"].toString();
    const auto type = util::Easing::easingToEnum(easingType);
    const auto range = util::Easing::rangeToEnum(easingRange);
    if (util::Easing::getTypeName(type) != easingType || util::Easing::getRangeName(range) != easingRange) {
        return false;
    }

    for (const QJsonValue& value : positions) {
        const QJsonObject position = value.toObject();
        if (!position["X"].isDouble() || !position["Y"].isDouble() || !position["Z"].isDouble()) {
            return false;
        }
    }

    FFDKey key;
    key.deserializeFromJson(aObject);
    aData = key.data();
    aData.easing().type = type;
    aData.easing().range = range;
    aData.easing().weight = aObject["eWeight"].toDouble();
    if (!aData.easing().isValidParam()) {
        return false;
    }
    aFrameOffset = aObject["FrameOffset"].toInt();
    return true;
}
}

MeshEditor::MeshEditor(Project& aProject, UILogger& aUILogger):
    mProject(aProject), mUILogger(aUILogger), mParam(), mCurrent(), mTarget(), mKeyOwner() {}

MeshEditor::~MeshEditor() { finalize(); }

bool MeshEditor::setTarget(core::ObjectNode* aTarget) {
    auto prev = mTarget.node;

    finalize();

    if (!aTarget || !aTarget->timeLine())
        return false;

    auto group = UILog::tr("Mesh Editor : ");

    // for layer only
    if (aTarget->type() != ObjectType_Layer) {
        mUILogger.pushLog(group + UILog::tr("The object can't own a mesh key."), UILogType_Info);
        return false;
    }

    QString message;

    resetTarget(prev, aTarget, &message);

    if (!message.isEmpty()) {
        mUILogger.pushLog(group + message, UILogType_Warn);
    }

    return mTarget && mKeyOwner;
}

void MeshEditor::updateParam(const MeshParam& aParam) {
    const MeshParam prev = mParam;
    mParam = aParam;

    if (prev.mode != mParam.mode) {
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool MeshEditor::copyImageMeshData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select a layer before copying mesh data."), UILogType_Info);
        return false;
    }

    TimeLine& line = *mTarget->timeLine();
    const TimeInfo time = mProject.currentTimeInfo();
    auto imageKey = static_cast<ImageKey*>(TimeKeyGatherer::findLastKey(line.map(TimeKeyType_Image), time.frame));
    if (!imageKey) {
        imageKey = static_cast<ImageKey*>(line.defaultKey(TimeKeyType_Image));
    }
    if (!imageKey) {
        mUILogger.pushLog(UILog::tr("The layer has no image mesh to copy."), UILogType_Info);
        return false;
    }

    CurrentGLContext context;
    MeshKey meshData;
    if (!meshData.data().copyFrom(imageKey->data().gridMesh())) {
        mUILogger.pushLog(UILog::tr("The image mesh could not be copied."), UILogType_Warn);
        return false;
    }

    auto mimeData = new QMimeData();
    mimeData->setData(kMeshDataMimeType, QJsonDocument(meshData.data().serializeToJson()).toJson());
    QGuiApplication::clipboard()->setMimeData(mimeData);
    mUILogger.pushLog(UILog::tr("Image mesh data copied to the clipboard."), UILogType_Info);
    return true;
}

bool MeshEditor::pasteMeshData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select a layer before pasting mesh data."), UILogType_Info);
        return false;
    }

    const QMimeData* mimeData = QGuiApplication::clipboard()->mimeData();
    if (!mimeData->hasFormat(kMeshDataMimeType)) {
        mUILogger.pushLog(UILog::tr("The clipboard does not contain mesh data."), UILogType_Info);
        return false;
    }

    const QJsonDocument document = QJsonDocument::fromJson(mimeData->data(kMeshDataMimeType));
    if (!document.isObject()) {
        mUILogger.pushLog(UILog::tr("The clipboard mesh data is invalid."), UILogType_Warn);
        return false;
    }

    TimeLine& line = *mTarget->timeLine();
    const int frame = mProject.animator().currentFrame().get();
    MeshKey* key = static_cast<MeshKey*>(line.timeKey(TimeKeyType_Mesh, frame));
    const bool createKey = !key;
    if (createKey) {
        key = new MeshKey();
    }

    CurrentGLContext context;
    MeshKey::Data nextData = key->data();
    if (!nextData.deserializeFromJson(document.object())) {
        if (createKey) {
            delete key;
        }
        mUILogger.pushLog(UILog::tr("The clipboard mesh data could not be loaded."), UILogType_Warn);
        return false;
    }
    if (!createKey && !key->children().empty() && !hasSameMeshGeometry(key->data(), nextData)) {
        mUILogger.pushLog(
            UILog::tr("The mesh cannot be replaced because dependent keys use its current topology."), UILogType_Warn
        );
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("Paste mesh data"));
    macro.grabListener(new mesh::Notifier(
        mProject, *mTarget.node, *key, createKey ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue
    ));

    if (createKey) {
        key->data() = nextData;
        stack.push(new cmnd::GrabNewObject<MeshKey>(key));
        stack.push(line.createPusher(TimeKeyType_Mesh, frame, key));
    } else {
        MeshKey::Data previousData = key->data();
        stack.push(new cmnd::Delegatable(
            [key, nextData]() { key->data() = nextData; },
            [key, previousData]() { key->data() = previousData; }
        ));
    }

    mUILogger.pushLog(UILog::tr("Mesh data pasted at the current frame."), UILogType_Info);
    return true;
}

bool MeshEditor::copyMeshAndFFDData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select a layer before copying mesh and FFD data."), UILogType_Info);
        return false;
    }

    TimeLine& line = *mTarget->timeLine();
    const TimeInfo time = mProject.currentTimeInfo();
    auto imageKey = static_cast<ImageKey*>(TimeKeyGatherer::findLastKey(line.map(TimeKeyType_Image), time.frame));
    if (!imageKey) {
        imageKey = static_cast<ImageKey*>(line.defaultKey(TimeKeyType_Image));
    }
    auto meshKey = static_cast<MeshKey*>(TimeKeyGatherer::findLastKey(line.map(TimeKeyType_Mesh), time.frame));
    TimeKey* sourceKey = nullptr;
    LayerMesh* sourceMesh = nullptr;
    if (imageKey && (!meshKey || imageKey->frame() > meshKey->frame())) {
        sourceKey = imageKey;
        sourceMesh = &imageKey->data().gridMesh();
    } else if (meshKey) {
        sourceKey = meshKey;
        sourceMesh = &meshKey->data();
    }
    if (!sourceKey || !sourceMesh) {
        mUILogger.pushLog(UILog::tr("The layer has no mesh to copy."), UILogType_Info);
        return false;
    }

    CurrentGLContext context;
    MeshKey meshData;
    if (imageKey && sourceKey == imageKey) {
        if (!meshData.data().copyFrom(*sourceMesh)) {
            mUILogger.pushLog(UILog::tr("The image mesh could not be copied."), UILogType_Warn);
            return false;
        }
    } else {
        meshData.data() = meshKey->data();
    }

    QJsonObject package;
    package["Version"] = 2;
    package["Mesh"] = meshData.data().serializeToJson();
    QJsonObject sourceImageMesh;
    if (imageKey) {
        MeshKey::Data sourceImageMeshData;
        if (!sourceImageMeshData.copyFrom(imageKey->data().gridMesh())) {
            mUILogger.pushLog(UILog::tr("The source image mesh could not be validated."), UILogType_Warn);
            return false;
        }
        sourceImageMesh = sourceImageMeshData.serializeToJson();
    }
    package["SourceImageMesh"] = sourceImageMesh;
    QJsonArray ffdKeys;
    const int sourceFrame = qMax(0, sourceKey->frame());
    const TimeLine::MapType& ffdMap = line.map(TimeKeyType_FFD);
    for (auto itr = ffdMap.cbegin(); itr != ffdMap.cend(); ++itr) {
        auto ffdKey = static_cast<FFDKey*>(itr.value());
        if (ffdKey->parent() != sourceKey) {
            continue;
        }
        if (ffdKey->data().count() != meshData.data().vertexCount()) {
            mUILogger.pushLog(UILog::tr("A dependent FFD key does not match the source mesh topology."), UILogType_Warn);
            return false;
        }
        QJsonObject ffdObject;
        ffdObject["FrameOffset"] = ffdKey->frame() - sourceFrame;
        ffdObject["eType"] = util::Easing::getTypeName(ffdKey->data().easing().type);
        ffdObject["eRange"] = util::Easing::getRangeName(ffdKey->data().easing().range);
        ffdObject["eWeight"] = ffdKey->data().easing().weight;
        ffdObject["FFD"] = ffdKey->serializeToJson();
        ffdKeys.append(ffdObject);
    }
    package["FFDKeys"] = ffdKeys;

    auto mimeData = new QMimeData();
    mimeData->setData(kMeshAndFFDDataMimeType, QJsonDocument(package).toJson());
    QGuiApplication::clipboard()->setMimeData(mimeData);
    mUILogger.pushLog(
        UILog::tr("Mesh and %1 dependent FFD key(s) copied to the clipboard.").arg(ffdKeys.size()), UILogType_Info
    );
    return true;
}

bool MeshEditor::pasteMeshAndFFDData() {
    if (!mTarget || !mTarget->timeLine()) {
        mUILogger.pushLog(UILog::tr("Select a layer before pasting mesh and FFD data."), UILogType_Info);
        return false;
    }

    const QMimeData* mimeData = QGuiApplication::clipboard()->mimeData();
    if (!mimeData->hasFormat(kMeshAndFFDDataMimeType)) {
        mUILogger.pushLog(UILog::tr("The clipboard does not contain mesh and FFD data."), UILogType_Info);
        return false;
    }

    const QJsonDocument document = QJsonDocument::fromJson(mimeData->data(kMeshAndFFDDataMimeType));
    if (!document.isObject() || document.object()["Version"].toInt() != 2) {
        mUILogger.pushLog(UILog::tr("The clipboard mesh and FFD data is invalid."), UILogType_Warn);
        return false;
    }

    const QJsonObject package = document.object();
    const QJsonObject meshJson = package["Mesh"].toObject();
    const QJsonObject sourceImageMeshJson = package["SourceImageMesh"].toObject();
    if (!package["FFDKeys"].isArray() ||
        (!sourceImageMeshJson.isEmpty() && !hasValidMeshDataObject(sourceImageMeshJson)) ||
        !hasValidMeshDataObject(meshJson)) {
        mUILogger.pushLog(UILog::tr("The clipboard mesh data is invalid."), UILogType_Warn);
        return false;
    }

    CurrentGLContext context;
    MeshKey::Data nextMeshData;
    if (!nextMeshData.deserializeFromJson(meshJson)) {
        mUILogger.pushLog(UILog::tr("The clipboard mesh data could not be loaded."), UILogType_Warn);
        return false;
    }

    struct FFDEntry {
        int frame;
        FFDKey::Data data;
    };
    QVector<FFDEntry> ffdEntries;
    const QJsonArray ffdKeys = package["FFDKeys"].toArray();
    const int currentFrame = mProject.animator().currentFrame().get();
    for (const QJsonValue& value : ffdKeys) {
        int frameOffset = 0;
        FFDEntry entry;
        if (!readFFDData(value.toObject(), nextMeshData.vertexCount(), frameOffset, entry.data)) {
            mUILogger.pushLog(UILog::tr("A dependent FFD key in the clipboard is invalid."), UILogType_Warn);
            return false;
        }
        entry.frame = currentFrame + frameOffset;
        if (entry.frame < 0 || mTarget->timeLine()->map(TimeKeyType_FFD).contains(entry.frame)) {
            mUILogger.pushLog(UILog::tr("The paste would create an invalid or occupied FFD frame."), UILogType_Warn);
            return false;
        }
        ffdEntries.push_back(entry);
    }

    TimeLine& line = *mTarget->timeLine();
    auto targetImageKey = static_cast<ImageKey*>(
        TimeKeyGatherer::findLastKey(line.map(TimeKeyType_Image), Frame(currentFrame))
    );
    if (!targetImageKey) {
        targetImageKey = static_cast<ImageKey*>(line.defaultKey(TimeKeyType_Image));
    }
    MeshKey* targetMeshKey = static_cast<MeshKey*>(line.timeKey(TimeKeyType_Mesh, currentFrame));
    const bool createMeshKey = !targetMeshKey;
    if (createMeshKey && targetImageKey) {
        if (sourceImageMeshJson.isEmpty()) {
            mUILogger.pushLog(
                UILog::tr("The clipboard does not contain source image data to verify mesh compatibility."),
                UILogType_Warn
            );
            return false;
        }
        MeshKey::Data sourceImageMesh;
        MeshKey::Data targetImageMesh;
        if (!sourceImageMesh.deserializeFromJson(sourceImageMeshJson) ||
            !targetImageMesh.copyFrom(targetImageKey->data().gridMesh()) ||
            !hasSameMeshShape(sourceImageMesh, targetImageMesh)) {
            mUILogger.pushLog(
                UILog::tr("The source and target image meshes are incompatible."), UILogType_Warn
            );
            return false;
        }
        nextMeshData.setOriginOffset(targetImageKey->data().imageOffset());
    }
    if (targetMeshKey) {
        MeshKey::Data targetData = targetMeshKey->data();
        if (!hasSameMeshGeometry(targetData, nextMeshData)) {
            mUILogger.pushLog(
                UILog::tr("A different mesh key already exists at the current frame."), UILogType_Warn
            );
            return false;
        }
    }

    if (createMeshKey) {
        targetMeshKey = new MeshKey();
        targetMeshKey->data() = nextMeshData;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("Paste mesh and FFD data"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_PushKey);
    notifier->event().pushTarget(*mTarget.node, TimeKeyType_Mesh, currentFrame);
    for (const FFDEntry& entry : ffdEntries) {
        notifier->event().pushTarget(*mTarget.node, TimeKeyType_FFD, entry.frame);
    }
    macro.grabListener(notifier);

    if (createMeshKey) {
        stack.push(new cmnd::GrabNewObject<MeshKey>(targetMeshKey));
        stack.push(line.createPusher(TimeKeyType_Mesh, currentFrame, targetMeshKey));
    }
    for (const FFDEntry& entry : ffdEntries) {
        auto key = new FFDKey();
        key->setFrame(entry.frame);
        key->data() = entry.data;
        stack.push(new cmnd::GrabNewObject<FFDKey>(key));
        stack.push(line.createPusher(TimeKeyType_FFD, entry.frame, key));
        stack.push(new cmnd::PushBackTree<TimeKey>(&targetMeshKey->children(), key));
    }

    mUILogger.pushLog(
        UILog::tr("Mesh and %1 dependent FFD key(s) pasted.").arg(ffdEntries.size()), UILogType_Info
    );
    return true;
}

bool MeshEditor::updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) {
    if (mCurrent) {
        return mCurrent->updateCursor(aCamera, aCursor);
    }
    return false;
}

void MeshEditor::updateEvent(EventType) { resetCurrentTarget(); }

void MeshEditor::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    if (mCurrent) {
        return mCurrent->renderQt(aInfo, aPainter);
    }
}

void MeshEditor::finalize() {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();
    mTarget.clear();
}

void MeshEditor::resetTarget(ObjectNode* aPrev, ObjectNode* aNext, QString* aMessage) {
    (void)aPrev;
    mTarget.node = aNext;
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();

    // read srt matrix
    if (mTarget) {
        XC_PTR_ASSERT(mTarget->timeLine());

        bool success = false;
        mTarget.mtx = mTarget->timeLine()->current().srt().worldCSRTMatrix();
        const int frame = mProject.animator().currentFrame().get();
        MeshKey* meshKey = static_cast<MeshKey*>(mTarget->timeLine()->timeKey(TimeKeyType_Mesh, frame));
        if (meshKey) {
            mTarget.mtx.translate(meshKey->data().originOffset());
        }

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

void MeshEditor::resetCurrentTarget() { resetTarget(mTarget.node, mTarget.node); }

void MeshEditor::createMode() {
    mCurrent.reset();

    if (!mTarget || !mKeyOwner.key)
        return;

    switch (mParam.mode) {
    case 0:
        mCurrent.reset(new mesh::CreateMode(mProject, mTarget, mKeyOwner));
        break;
    case 1:
        mCurrent.reset(new mesh::DeleteMode(mProject, mTarget, mKeyOwner));
        break;
    case 2:
        mCurrent.reset(new mesh::SplitMode(mProject, mTarget, mKeyOwner));
        break;

    default:
        break;
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

void MeshEditor::initializeKey(TimeLine& aLine) {
    const TimeLine::MapType& map = aLine.map(TimeKeyType_Mesh);
    const int frame = mProject.animator().currentFrame().get();

    if (map.contains(frame)) {
        // a key is exists
        mKeyOwner.key = static_cast<MeshKey*>(map.value(frame));
        XC_PTR_ASSERT(mKeyOwner.key);
        mKeyOwner.ownsKey = false;
    } else {
        // create new key
        mKeyOwner.key = new MeshKey();
        mKeyOwner.ownsKey = true;
    }
}

} // namespace ctrl
