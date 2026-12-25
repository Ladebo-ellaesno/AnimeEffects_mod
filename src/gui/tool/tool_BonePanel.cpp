#include "gui/tool/tool_BonePanel.h"
#include "gui/tool/tool_ItemTable.h"

namespace {
int kButtonSize = 23;
int kButtonSpace = kButtonSize;
} // namespace

namespace gui {
namespace tool {

    BonePanel::BonePanel(QWidget* aParent, GUIResources& aResources):
        QGroupBox(aParent),
        mResources(aResources),
        mParam(),
        mTypeGroup(),
        mPIRadius(),
        mPIPressure(),
        mEIRadius(),
        mEIPressure(),
        mCopyBone(),
        mPasteBone() {
        this->setTitle(tr("Bone Building"));
        createMode();
        updateTypeParam(mParam.mode);
    }

    void BonePanel::createMode() {
        if (mResources.getTheme().contains("high_dpi")) {
            kButtonSize = 36;
            kButtonSpace = kButtonSize;
        }

        // type
        mTypeGroup.reset(new SingleOutItem(ctrl::BoneEditMode_TERM, QSize(kButtonSpace, kButtonSpace), this));
        mTypeGroup->setChoice(mParam.mode);
        mTypeGroup->setToolTips(
            QStringList() << tr("Add bones") << tr("Remove bones") << tr("Move joints") << tr("Bind bone to node")
                          << tr("Adjust influence") << tr("Paint influence") << tr("Erase influence")
                          << tr("Edit influence region") << tr("Use automatic influence")
        );
        mTypeGroup->setIcons(
            QVector<QIcon>() << mResources.icon("plus") << mResources.icon("minus") << mResources.icon("move")
                             << mResources.icon("bind") << mResources.icon("influence") << mResources.icon("pencil")
                             << mResources.icon("eraser") << mResources.icon("pencil") << mResources.icon("influence")
        );

        mTypeGroup->connect([=](int aIndex) {
            this->mParam.mode = (ctrl::BoneEditMode)aIndex;
            this->updateTypeParam((ctrl::BoneEditMode)aIndex);
            this->onParamUpdated(true);
        });

        static const int kScale = 100;

        // paint influence radius
        mPIRadius.reset(new SliderItem(tr("Radius"), this->palette(), this));
        mPIRadius->setAttribute(util::Range(5, 1000), mParam.piRadius, 50);
        mPIRadius->connectOnChanged([=](int aValue) {
            this->mParam.piRadius = aValue;
            this->onParamUpdated(false);
        });

        // paint influence pressure
        mPIPressure.reset(new SliderItem(tr("Pressure"), this->palette(), this));
        mPIPressure->setAttribute(util::Range(0, kScale), mParam.piPressure * kScale, kScale / 10);
        mPIPressure->connectOnMoved([=](int aValue) {
            this->mParam.piPressure = (float)aValue / kScale;
            this->onParamUpdated(false);
        });
        // erase influence radius
        mEIRadius.reset(new SliderItem(tr("Radius"), this->palette(), this));
        mEIRadius->setAttribute(util::Range(5, 1000), mParam.eiRadius, 50);
        mEIRadius->connectOnChanged([=](int aValue) {
            this->mParam.eiRadius = aValue;
            this->onParamUpdated(false);
        });

        // erase influence pressure
        mEIPressure.reset(new SliderItem(tr("Pressure"), this->palette(), this));
        mEIPressure->setAttribute(util::Range(0, kScale), mParam.eiPressure * kScale, kScale / 10);
        mEIPressure->connectOnMoved([=](int aValue) {
            this->mParam.eiPressure = (float)aValue / kScale;
            this->onParamUpdated(false);
        });

        mCopyBone = new QPushButton(tr("Copy Bones"), this);
        mCopyBone->setToolTip(tr("Copy the current bone hierarchy and influence ranges."));
        connect(mCopyBone, &QPushButton::clicked, this, [=]() { onCopyBonesRequested(); });

        mPasteBone = new QPushButton(tr("Paste Bones"), this);
        mPasteBone->setToolTip(tr("Paste the copied bone hierarchy into this layer."));
        connect(mPasteBone, &QPushButton::clicked, this, [=]() { onPasteBonesRequested(); });
    }

    void BonePanel::updateTypeParam(ctrl::BoneEditMode aType) {
        const bool isCreate = aType == ctrl::BoneEditMode_Create;
        mCopyBone->setVisible(isCreate);
        mPasteBone->setVisible(isCreate);
        if (aType == ctrl::BoneEditMode_PaintInfl) {
            mPIRadius->show();
            mPIPressure->show();
        } else {
            mPIRadius->hide();
            mPIPressure->hide();
        }

        if (aType == ctrl::BoneEditMode_EraseInfl) {
            mEIRadius->show();
            mEIPressure->show();
        } else {
            mEIRadius->hide();
            mEIPressure->hide();
        }
    }

    int BonePanel::updateGeometry(const QPoint& aPos, int aWidth) {
        static const int kItemLeft = 8;
        static const int kItemTop = 26;

        const int itemWidth = aWidth - kItemLeft * 2;
        QPoint curPos(kItemLeft, kItemTop);

        // type
        curPos.setY(mTypeGroup->updateGeometry(curPos, itemWidth) + curPos.y() + 5);

        if (mParam.mode == ctrl::BoneEditMode_PaintInfl) {
            // radius
            curPos.setY(mPIRadius->updateGeometry(curPos, itemWidth) + curPos.y() + 5);
            // pressure
            curPos.setY(mPIPressure->updateGeometry(curPos, itemWidth) + curPos.y() + 5);
        } else if (mParam.mode == ctrl::BoneEditMode_EraseInfl) {
            // radius
            curPos.setY(mEIRadius->updateGeometry(curPos, itemWidth) + curPos.y() + 5);
            // pressure
            curPos.setY(mEIPressure->updateGeometry(curPos, itemWidth) + curPos.y() + 5);
        }

        if (mParam.mode == ctrl::BoneEditMode_Create) {
            mCopyBone->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
            curPos.setY(curPos.y() + 27);
            mPasteBone->setGeometry(curPos.x(), curPos.y(), itemWidth, 24);
            curPos.setY(curPos.y() + 27);
        }

        // myself
        this->setGeometry(aPos.x(), aPos.y(), aWidth, curPos.y());

        return aPos.y() + curPos.y();
    }

} // namespace tool
} // namespace gui
