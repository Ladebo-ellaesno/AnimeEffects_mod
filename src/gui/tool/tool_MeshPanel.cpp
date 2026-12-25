#include "gui/tool/tool_MeshPanel.h"
#include "gui/tool/tool_ItemTable.h"

namespace {
int kButtonSize = 23;
int kButtonSpace = kButtonSize;
} // namespace

namespace gui {
namespace tool {

    MeshPanel::MeshPanel(QWidget* aParent, GUIResources& aResources):
        QGroupBox(aParent), mResources(aResources), mParam(), mTypeGroup(), mCopyMeshData(), mPasteMeshData(),
        mCopyMeshAndFFDData(), mPasteMeshAndFFDData() {
        this->setTitle(tr("Mesh Editing"));
        createMode();
    }

    void MeshPanel::createMode() {
        if (mResources.getTheme().contains("high_dpi")) {
            kButtonSize = 36;
            kButtonSpace = kButtonSize;
        }
        // type
        mTypeGroup.reset(new SingleOutItem(3, QSize(kButtonSpace, kButtonSpace), this));
        mTypeGroup->setChoice(mParam.mode);
        mTypeGroup->setToolTips(QStringList() << tr("Add a vertex") << tr("Delete a vertex") << tr("Split a polygon"));
        mTypeGroup->setIcons(
            QVector<QIcon>() << mResources.icon("plus") << mResources.icon("minus") << mResources.icon("pencil")
        );
        mTypeGroup->connect([=](int aIndex) {
            this->mParam.mode = aIndex;
            this->onParamUpdated(true);
        });

        mCopyMeshData = new QPushButton(tr("Copy Mesh Data"), this);
        mCopyMeshData->setToolTip(tr("Copy the image mesh at the current frame."));
        connect(mCopyMeshData, &QPushButton::clicked, this, [=]() { onCopyMeshDataRequested(); });

        mPasteMeshData = new QPushButton(tr("Paste Mesh Data"), this);
        mPasteMeshData->setToolTip(tr("Paste mesh data into a mesh key at the current frame."));
        connect(mPasteMeshData, &QPushButton::clicked, this, [=]() { onPasteMeshDataRequested(); });

        mCopyMeshAndFFDData = new QPushButton(tr("Copy Mesh + FFD"), this);
        mCopyMeshAndFFDData->setToolTip(tr("Copy the current mesh and its dependent FFD keys."));
        connect(mCopyMeshAndFFDData, &QPushButton::clicked, this, [=]() { onCopyMeshAndFFDDataRequested(); });

        mPasteMeshAndFFDData = new QPushButton(tr("Paste Mesh + FFD"), this);
        mPasteMeshAndFFDData->setToolTip(tr("Paste the mesh and dependent FFD keys at the current frame."));
        connect(mPasteMeshAndFFDData, &QPushButton::clicked, this, [=]() { onPasteMeshAndFFDDataRequested(); });
    }

    int MeshPanel::updateGeometry(const QPoint& aPos, int aWidth) {
        static const int kItemLeft = 8;
        static const int kItemTop = 26;

        const int itemWidth = aWidth - kItemLeft * 2;
        QPoint curPos(kItemLeft, kItemTop);

        // type
        curPos.setY(mTypeGroup->updateGeometry(curPos, itemWidth) + curPos.y() + 5);

        mCopyMeshData->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
        curPos.setY(curPos.y() + 27);
        mPasteMeshData->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
        curPos.setY(curPos.y() + 27);
        mCopyMeshAndFFDData->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
        curPos.setY(curPos.y() + 27);
        mPasteMeshAndFFDData->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
        curPos.setY(curPos.y() + 27);

        // myself
        this->setGeometry(aPos.x(), aPos.y(), aWidth, curPos.y());

        return aPos.y() + curPos.y();
    }

} // namespace tool
} // namespace gui
