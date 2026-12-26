#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QDragMoveEvent>
#include <QStyleOptionSlider>
#include <QModelIndexList>
#include <QSignalBlocker>
#include <QTreeWidgetItemIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QProxyStyle>
#include <QVBoxLayout>
#include <algorithm>
#include <fstream>
#include <set>
#include <utility>
#include <vector>
#include "ctrl/Exporter.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/ProjectSaver.h"
#include "ctrl/TimeLineEditor.h"
#include "ctrl/TimeLineUtil.h"
#include "qmessagebox.h"
#include "gl/Global.h"
#include "util/TreeUtil.h"
#include "util/LinkPointer.h"
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "cmnd/BasicCommands.h"
#include "core/LayerNode.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "img/BlendMode.h"
#include "img/PSDReader.h"
#include "img/Util.h"
#include "img/ResourceNode.h"
#include "ctrl/TimeLineRow.h"
#include "ctrl/CmndName.h"
#include "gui/ObjectTreeWidget.h"
#include "gui/MainMenuBar.h"
#include "gui/ResourceDialog.h"
#include "gui/ProjectHook.h"
#include "gui/obj/obj_MoveItem.h"
#include "gui/obj/obj_InsertItem.h"
#include "gui/obj/obj_RemoveItem.h"
#include "gui/obj/obj_Notifiers.h"
#include "gui/obj/obj_Util.h"
#include "ctrl/ffd/ffd_Target.h"
#include <iostream>
#include <sstream>

namespace {
static const int kTopItemSize = 22;
static const int kItemSize = ctrl::TimeLineRow::kHeight;
static const int kItemSizeInc = ctrl::TimeLineRow::kIncrease;

class PSDSequenceOrderDialog: public QDialog {
public:
    PSDSequenceOrderDialog(int aLayerCount, QWidget* aParent): QDialog(aParent), mOrder() {
        setWindowTitle(tr("Import sequence from PSD"));
        setWindowFlag(Qt::Tool, true);

        auto layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(tr("Import %1 layers as sequence from:").arg(aLayerCount), this));

        mOrder = new QComboBox(this);
        mOrder->addItem(tr("top to bottom"));
        mOrder->addItem(tr("bottom to top"));
        layout->addWidget(mOrder);

        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Aceptar"));
        buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancelar"));
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
    }

    bool isTopToBottom() const { return mOrder->currentIndex() == 0; }

private:
    QComboBox* mOrder;
};

struct PSDSequenceLayer {
    PSDSequenceLayer(img::PSDFormat::Layer* aLayer, const QString& aName): layer(aLayer), name(aName) {}
    img::PSDFormat::Layer* layer;
    QString name;
};

std::vector<PSDSequenceLayer> collectVisiblePSDSequenceLayers(img::PSDFormat& aFormat) {
    std::vector<PSDSequenceLayer> result;
    std::vector<bool> folderVisibility(1, true);
    img::Util::TextFilter textFilter(aFormat);

    auto& layers = aFormat.layerAndMaskInfo().layers;
    // PSD layer records are stored in reverse display order.
    for (auto iterator = layers.rbegin(); iterator != layers.rend(); ++iterator) {
        auto& layerPtr = *iterator;
        img::PSDFormat::Layer& layer = *layerPtr;
        if (layer.entryType == img::PSDFormat::LayerEntryType_Layer) {
            if (folderVisibility.back() && layer.isVisible()) {
                result.push_back(PSDSequenceLayer(&layer, textFilter.get(layer.name)));
            }
        } else if (layer.entryType == img::PSDFormat::LayerEntryType_Bounding) {
            if (folderVisibility.size() > 1)
                folderVisibility.pop_back();
        } else {
            folderVisibility.push_back(folderVisibility.back() && layer.isVisible());
        }
    }
    return result;
}

class VisibilityRestore {
public:
    VisibilityRestore(core::ObjectTree& aTree, core::ObjectNode& aTarget): mVisibility() {
        std::set<core::ObjectNode*> included;
        std::vector<core::ObjectNode*> pending;

        auto includeSubtree = [&](core::ObjectNode* aRoot) {
            if (!aRoot)
                return;
            if (included.insert(aRoot).second) {
                pending.push_back(aRoot);
            }
            core::ObjectNode::Iterator iterator(aRoot);
            while (iterator.hasNext()) {
                core::ObjectNode* node = iterator.next();
                if (included.insert(node).second) {
                    pending.push_back(node);
                }
            }
        };

        includeSubtree(&aTarget);
        for (core::ObjectNode* parent = aTarget.parent(); parent; parent = parent->parent()) {
            if (included.insert(parent).second) {
                pending.push_back(parent);
            }
        }

        while (!pending.empty()) {
            core::ObjectNode* node = pending.back();
            pending.pop_back();
            core::Renderer* renderer = node->renderer();
            if (!renderer)
                continue;

            if (renderer->isClipped()) {
                core::ObjectNode* clippedLayer = node;
                while (clippedLayer->prevSib() && clippedLayer->prevSib()->renderer() &&
                       clippedLayer->prevSib()->renderer()->isClipped()) {
                    clippedLayer = clippedLayer->prevSib();
                }
                while (clippedLayer && clippedLayer->renderer() && clippedLayer->renderer()->isClipped()) {
                    includeSubtree(clippedLayer);
                    clippedLayer = clippedLayer->nextSib();
                }
                if (clippedLayer && clippedLayer->renderer() && !clippedLayer->renderer()->isClipped()) {
                    includeSubtree(clippedLayer);
                }
            } else {
                core::ObjectNode* clippedLayer = node->prevSib();
                while (clippedLayer && clippedLayer->renderer() && clippedLayer->renderer()->isClipped()) {
                    includeSubtree(clippedLayer);
                    clippedLayer = clippedLayer->prevSib();
                }
            }
        }

        core::ObjectNode* topNode = aTree.topNode();
        if (topNode) {
            mVisibility.push_back(std::make_pair(topNode, topNode->isVisible()));
            core::ObjectNode::Iterator iterator(topNode);
            while (iterator.hasNext()) {
                core::ObjectNode* node = iterator.next();
                mVisibility.push_back(std::make_pair(node, node->isVisible()));
            }
            for (const auto& entry : mVisibility) {
                entry.first->setVisibility(included.count(entry.first) != 0);
            }
        }
    }

    ~VisibilityRestore() {
        for (const auto& entry : mVisibility) {
            entry.first->setVisibility(entry.second);
        }
    }

private:
    std::vector<std::pair<core::ObjectNode*, bool>> mVisibility;
};

class LayerImportReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

class ImportedResourceTreeCommand: public cmnd::Stable {
public:
    ImportedResourceTreeCommand(
        core::ResourceHolder& aHolder, const core::ResourceHolder::ImageTree& aTree, int aIndex
    ): mHolder(aHolder), mTree(aTree), mIndex(aIndex), mAttached(false) {}

    ~ImportedResourceTreeCommand() {
        if (!mAttached)
            delete mTree.topNode;
    }

    void exec() override { redo(); }
    void undo() override {
        mHolder.removeImageTree(mIndex);
        mAttached = false;
    }
    void redo() override {
        mHolder.insertImageTree(mTree, mIndex);
        mAttached = true;
    }

private:
    core::ResourceHolder& mHolder;
    core::ResourceHolder::ImageTree mTree;
    int mIndex;
    bool mAttached;
};

class ImportedResourcesNotifier: public cmnd::Listener {
public:
    ImportedResourcesNotifier(gui::ViaPoint& aViaPoint, core::Project& aProject):
        mViaPoint(aViaPoint), mProject(aProject), mEvent(aProject) {
        mEvent.setType(core::ResourceEvent::Type_AddTree);
    }

    void setRoot(img::ResourceNode& aNode) { mEvent.setRoot(aNode); }
    void onExecuted() override { notify(false); }
    void onUndone() override { notify(true); }
    void onRedone() override { notify(false); }

private:
    void notify(bool aIsUndo) {
        mProject.onResourceModified(mEvent, aIsUndo);
        if (mViaPoint.resourceDialog())
            mViaPoint.resourceDialog()->refreshResources();
    }

    gui::ViaPoint& mViaPoint;
    core::Project& mProject;
    core::ResourceEvent mEvent;
};
} // namespace

namespace gui {

//-------------------------------------------------------------------------------------------------
ObjectTreeWidget::ObjectTreeWidget(ViaPoint& aViaPoint, GUIResources& aResources, QWidget* aParent):
    QTreeWidget(aParent),
    mViaPoint(aViaPoint),
    mGUIResources(aResources),
    mProject(),
    mTimeLineSlot(),
    mStoreInsert(false),
    mRemovedPositions(),
    mInsertedPositions(),
    mMacroScope(),
    mObjTreeNotifier(),
    mDragIndex(),
    mDropIndicatorPos(),
    mActionItem(),
    mSlimAction(),
    mRenameAction(),
    mObjectAction(),
    mFolderAction(),
    mImportPSDSequenceAction(),
    mExportCurrentFrameAction(),
    mDeleteAction(),
    mSpacePressed(false),
    mPanningTimeline(false),
    mPanLastX(0),
    mPanStartY(0),
    mPanStartSliderTop(0),
    mPanStartScrollValue(0),
    mPanSliderTravel(0) {
    this->setObjectName("objectTree");
    this->setFocusPolicy(Qt::StrongFocus);
    this->viewport()->installEventFilter(this);
    this->setContextMenuPolicy(Qt::CustomContextMenu);
    this->setSelectionMode(QAbstractItemView::ExtendedSelection);
    this->setHeaderHidden(true);
    this->setAnimated(true);
    this->setUniformRowHeights(false);
    this->setEditTriggers(QAbstractItemView::NoEditTriggers);
    this->setDragDropMode(DragDropMode::InternalMove);
    this->setDefaultDropAction(Qt::TargetMoveAction);
    // this->setAlternatingRowColors(true);
    this->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    this->setHorizontalScrollMode(QAbstractItemView::ScrollPerItem);
    // this->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    // this->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    this->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    this->setColumnCount(kColumnCount);

    if (this->invisibleRootItem()) {
        this->invisibleRootItem()->setFlags(Qt::NoItemFlags);
    }
    this->connect(this, &QWidget::customContextMenuRequested, this, &ObjectTreeWidget::onContextMenuRequested);
    this->connect(this, &QTreeWidget::itemChanged, this, &ObjectTreeWidget::onItemChanged);
    this->connect(this, &QTreeWidget::itemClicked, this, &ObjectTreeWidget::onItemClicked);
    this->connect(this, &QTreeWidget::itemDoubleClicked, this, &ObjectTreeWidget::onItemDoubleClicked);
    this->connect(this, &QTreeWidget::itemCollapsed, this, &ObjectTreeWidget::onItemCollapsed);
    this->connect(this, &QTreeWidget::itemExpanded, this, &ObjectTreeWidget::onItemExpanded);
    this->connect(this, &QTreeWidget::itemSelectionChanged, this, &ObjectTreeWidget::onItemSelectionChanged);

    mGUIResources.onThemeChanged.connect(this, &ObjectTreeWidget::onThemeUpdated);

    {
        mSlimAction = new QAction(tr("Contract"), this);
        mSlimAction->connect(mSlimAction, &QAction::triggered, this, &ObjectTreeWidget::onSlimActionTriggered);

        mRenameAction = new QAction(tr("Rename"), this);
        mRenameAction->connect(mRenameAction, &QAction::triggered, this, &ObjectTreeWidget::onRenameActionTriggered);

        mPasteAction = new QAction(tr("Paste from clipboard"), this);
        mPasteAction->connect(mPasteAction, &QAction::triggered, this, &ObjectTreeWidget::onPasteActionTriggered);

        mObjectAction = new QAction(tr("Create layer"), this);
        mObjectAction->connect(mObjectAction, &QAction::triggered, this, &ObjectTreeWidget::onObjectActionTriggered);

        mFolderAction = new QAction(tr("Create folder"), this);
        mFolderAction->connect(mFolderAction, &QAction::triggered, this, &ObjectTreeWidget::onFolderActionTriggered);

        mImportPSDSequenceAction = new QAction(tr("Import sequence from PSD"), this);
        mImportPSDSequenceAction->connect(
            mImportPSDSequenceAction, &QAction::triggered, this, &ObjectTreeWidget::onImportPSDSequenceTriggered
        );

        mExportCurrentFrameAction = new QAction(tr("Export current frame"), this);
        mExportCurrentFrameAction->connect(
            mExportCurrentFrameAction, &QAction::triggered, this, &ObjectTreeWidget::onExportCurrentFrameTriggered
        );

        mDeleteAction = new QAction(tr("Delete"), this);
        mDeleteAction->connect(mDeleteAction, &QAction::triggered, this, &ObjectTreeWidget::onDeleteActionTriggered);
    }
}

void ObjectTreeWidget::setProject(core::Project* aProject) {
    // finalize
    if (mProject) {
        mProject->onTimeLineModified.disconnect(mTimeLineSlot);

        auto treeCount = this->topLevelItemCount();
        if (treeCount > 0) {
            QScopedPointer<QVector<QTreeWidgetItem*>> trees(new QVector<QTreeWidgetItem*>());
            for (int i = 0; i < treeCount; ++i) {
                trees->push_back(this->takeTopLevelItem(0));
            }

            // save
            auto hook = static_cast<ProjectHook*>(mProject->hook());
            hook->grabObjectTrees(trees.take());
        }
    }
    XC_ASSERT(this->topLevelItemCount() == 0);
    this->clear(); // fail-safe code

    // update reference
    if (aProject) {
        mProject = aProject->pointee();
    } else {
        mProject.reset();
    }

    // setup
    if (mProject) {

        mTimeLineSlot = mProject->onTimeLineModified.connect(this, &ObjectTreeWidget::onTimeLineModified);

        auto hook = static_cast<ProjectHook*>(mProject->hook());
        // load trees
        if (hook && hook->hasObjectTrees()) {
            QScopedPointer<QVector<QTreeWidgetItem*>> trees(hook->releaseObjectTrees());
            for (auto tree : *trees) {
                this->addTopLevelItem(tree);
            }
            trees.reset();
        } else {
            createTree(&(mProject->objectTree()));
        }
    }
    notifyViewUpdated();
}

core::ObjectNode* ObjectTreeWidget::findSelectingRepresentNode() {
    QList<QTreeWidgetItem*> items = selectedItems();
    core::ObjectNode* node = nullptr;

    for (auto item : items) {
        obj::Item* objItem = obj::Item::cast(item);
        if (objItem && !objItem->isTopNode()) {
            if (node)
                return nullptr;
            node = &objItem->node();
        }
    }
    return node;
}

void ObjectTreeWidget::selectNode(core::ObjectNode* aNode) {
    if (!aNode)
        return;

    QTreeWidgetItem* targetItem = nullptr;
    for (QTreeWidgetItemIterator itr(this); *itr; ++itr) {
        obj::Item* item = obj::Item::cast(*itr);
        if (item && !item->isTopNode() && &item->node() == aNode) {
            targetItem = item;
            break;
        }
    }
    if (!targetItem)
        return;

    for (QTreeWidgetItem* parent = targetItem->parent(); parent; parent = parent->parent())
        parent->setExpanded(true);
    {
        const QSignalBlocker blocker(this);
        clearSelection();
        setCurrentItem(targetItem);
        targetItem->setSelected(true);
    }
    scrollToItem(targetItem);
    onSelectionChanged(aNode);
}

void ObjectTreeWidget::exportSelectedLayers() {
    if (!mProject)
        return;

    QSet<const core::ObjectNode*> selectedNodes;
    for (QTreeWidgetItem* item : selectedItems()) {
        const obj::Item* objectItem = obj::Item::cast(item);
        if (objectItem && !objectItem->isTopNode())
            selectedNodes.insert(&objectItem->node());
    }

    QVector<const core::ObjectNode*> roots;
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        const obj::Item* objectItem = obj::Item::cast(*it);
        if (!objectItem || objectItem->isTopNode())
            continue;
        const core::ObjectNode* node = &objectItem->node();
        if (!selectedNodes.contains(node))
            continue;

        bool selectedAncestor = false;
        for (const core::ObjectNode* parent = node->parent(); parent; parent = parent->parent()) {
            if (selectedNodes.contains(parent)) {
                selectedAncestor = true;
                break;
            }
        }
        if (!selectedAncestor)
            roots.push_back(node);
    }

    if (roots.isEmpty()) {
        QMessageBox::information(this, tr("Export Selected Layers"), tr("Select one or more layers or folders first."));
        return;
    }

    QString path = QFileDialog::getSaveFileName(
        this, tr("Export Selected Layers"), QString(), tr("AnimeEffects layer bundle (*.aelayers)")
    );
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".aelayers";

    ctrl::ProjectSaver saver;
    if (!saver.saveLayers(path, *mProject, roots))
        QMessageBox::warning(this, tr("Export Layers Error"), saver.log());
}

void ObjectTreeWidget::importLayers() {
    if (!mProject)
        return;

    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import Layers"), QString(), tr("AnimeEffects layer bundle (*.aelayers)")
    );
    if (path.isEmpty())
        return;

    core::Project source(QString(), mProject->animator(), nullptr);
    source.resourceHolder().setRootPath(QFileInfo(path).path());
    ctrl::ProjectLoader loader;
    LayerImportReporter reporter;
    gl::Global::makeCurrent();
    if (!loader.loadLayers(
            path, source, mProject->objectTree().shaderHolder(), mViaPoint.glDeviceInfo(), reporter
        )) {
        QMessageBox::warning(
            this,
            tr("Import Layers Error"),
            tr("The layer bundle could not be loaded. If it contains bones linked to other layers, include those layers in the export selection.\n\n%1")
                .arg(loader.log().join("\n"))
        );
        return;
    }

    core::ObjectNode* sourceRoot = source.objectTree().topNode();
    core::ObjectNode* destinationRoot = mProject->objectTree().topNode();
    obj::Item* destinationItem = obj::Item::cast(topLevelItem(0));
    if (!sourceRoot || sourceRoot->children().empty() || !destinationRoot || !destinationItem) {
        QMessageBox::warning(this, tr("Import Layers Error"), tr("The bundle contains no importable layers."));
        return;
    }

    const int oldMaxFrame = mProject->attribute().maxFrame();
    const int newMaxFrame = std::max(oldMaxFrame, source.attribute().maxFrame());
    int treeIndex = static_cast<int>(destinationRoot->children().size());
    int itemIndex = destinationItem->childCount();

    cmnd::ScopedMacro macro(mProject->commandStack(), tr("Import layers"));
    auto treeNotifier = new core::ObjectTreeNotifier(*mProject);
    treeNotifier->event().setType(core::ObjectTreeEvent::Type_Add);
    macro.grabListener(treeNotifier);
    macro.grabListener(new obj::RestructureNotifier(*this));

    QVector<core::ResourceHolder::ImageTree> importedResources;
    while (!source.resourceHolder().imageTrees().empty())
        importedResources.push_back(source.resourceHolder().popImageTree());
    std::reverse(importedResources.begin(), importedResources.end());
    if (!importedResources.isEmpty()) {
        auto resourceNotifier = new ImportedResourcesNotifier(mViaPoint, *mProject);
        resourceNotifier->setRoot(*importedResources.front().topNode);
        macro.grabListener(resourceNotifier);
    }
    int resourceIndex = static_cast<int>(mProject->resourceHolder().imageTrees().size());
    for (auto resourceTree : importedResources) {
        resourceTree.filePath.clear();
        mProject->commandStack().push(
            new ImportedResourceTreeCommand(mProject->resourceHolder(), resourceTree, resourceIndex++)
        );
    }

    while (!sourceRoot->children().empty()) {
        core::ObjectNode* node = sourceRoot->children().popFront();
        treeNotifier->event().pushTarget(destinationRoot, *node);
        mProject->commandStack().push(new cmnd::GrabNewObject<core::ObjectNode>(node));
        mProject->commandStack().push(
            new cmnd::InsertTree<core::ObjectNode>(&destinationRoot->children(), treeIndex++, node)
        );

        obj::Item* item = node->canHoldChild() ? createFolderItem(*node) : createFileItem(*node);
        if (node->canHoldChild())
            addItemRecursive(item, node);
        mProject->commandStack().push(new cmnd::GrabNewObject<obj::Item>(item));
        mProject->commandStack().push(new obj::InsertItem(*destinationItem, itemIndex++, *item));
    }

    if (newMaxFrame != oldMaxFrame) {
        core::Project* project = mProject.get();
        mProject->commandStack().push(new cmnd::Delegatable(
            [=]() {
                project->attribute().setMaxFrame(newMaxFrame);
                auto event = core::ProjectEvent::maxFrameChangeEvent(*project);
                project->onProjectAttributeModified(event, false);
                if (mViaPoint.mainMenuBar()) {
                    mViaPoint.mainMenuBar()->onProjectAttributeUpdated();
                    mViaPoint.mainMenuBar()->onVisualUpdated();
                }
            },
            [=]() {
                project->attribute().setMaxFrame(oldMaxFrame);
                auto event = core::ProjectEvent::maxFrameChangeEvent(*project);
                project->onProjectAttributeModified(event, true);
                if (mViaPoint.mainMenuBar()) {
                    mViaPoint.mainMenuBar()->onProjectAttributeUpdated();
                    mViaPoint.mainMenuBar()->onVisualUpdated();
                }
            }
        ));
    }
}

void ObjectTreeWidget::notifyViewUpdated() {
    onTreeViewUpdated(this->topLevelItem(0));
    onScrollUpdated(scrollHeight());
}

void ObjectTreeWidget::notifyRestructure() {
    onTreeViewUpdated(this->topLevelItem(0));
    onScrollUpdated(scrollHeight());
}

//-------------------------------------------------------------------------------------------------
void ObjectTreeWidget::createTree(core::ObjectTree* aTree) {
    this->clear();

    if (aTree) {
        core::ObjectNode* node = aTree->topNode();
        if (node) {
            obj::Item* item = new obj::Item(*this, *node);
            item->setSizeHint(kItemColumn, QSize(kTopItemSize, kTopItemSize));
            this->addTopLevelItem(item);
            addItemRecursive(item, node);
        }
    }
    notifyViewUpdated();
}

void ObjectTreeWidget::addItemRecursive(QTreeWidgetItem* aItem, core::ObjectNode* aNode) {
    const core::ObjectNode::Children& children = aNode->children();
    for (auto childNode : children) {
        if (childNode->canHoldChild()) {
            auto childItem = createFolderItem(*childNode);
            aItem->addChild(childItem);
            addItemRecursive(childItem, childNode);
        } else {
            aItem->addChild(createFileItem(*childNode));
        }
    }
}

int ObjectTreeWidget::itemHeight(const core::ObjectNode& aNode) const {
    return ctrl::TimeLineRow::calculateHeight(aNode);
}

obj::Item* ObjectTreeWidget::createFolderItem(core::ObjectNode& aNode) {

    obj::Item* item = new obj::Item(*this, aNode);
    item->setSizeHint(kItemColumn, QSize(kItemSize, itemHeight(aNode)));
    // item->setBackgroundColor(kItemColumn, QColor(235, 235, 235, 255));
    item->setIcon(kItemColumn, mGUIResources.icon("folder"));
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    item->setCheckState(kItemColumn, aNode.isVisible() ? Qt::Checked : Qt::Unchecked);
    return item;
}

obj::Item* ObjectTreeWidget::createFileItem(core::ObjectNode& aNode) {
    obj::Item* item = new obj::Item(*this, aNode);
    item->setSizeHint(kItemColumn, QSize(kItemSize, itemHeight(aNode)));
    item->setIcon(kItemColumn, mGUIResources.icon("filew"));
    item->setFlags(item->flags() & ~Qt::ItemIsDropEnabled);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    item->setCheckState(kItemColumn, aNode.isVisible() ? Qt::Checked : Qt::Unchecked);
    return item;
}

QModelIndex ObjectTreeWidget::cheatDragDropPos(QPoint& aPos) {
    static const int kMargin = 5;

    QModelIndex index = this->indexAt(aPos);
    if (index.isValid()) {
        QRect rect = this->visualRect(index);
        if (aPos.y() - rect.top() < kMargin) {
            aPos.setY(rect.top() + 1);
        }
        if (rect.bottom() - aPos.y() < kMargin) {
            aPos.setY(rect.bottom() - 1);
        }
    }
    return index;
}

QPoint ObjectTreeWidget::treeTopLeftPosition() const {
    if (topLevelItemCount()) {
        return visualItemRect(topLevelItem(0)).topLeft();
    }
    return QPoint();
}

void ObjectTreeWidget::endRenameEditor() {
    class NameChanger: public cmnd::Stable {
        core::ObjectNode& mNode;
        QTreeWidgetItem& mItem;
        QString mPrevName;
        QString mNextName;

    public:
        NameChanger(core::ObjectNode& aNode, QTreeWidgetItem& aItem, const QString& aName):
            mNode(aNode), mItem(aItem), mPrevName(), mNextName(aName) {}

        virtual QString name() const { return CmndName::tr("Rename object"); }

        virtual void exec() {
            mPrevName = mNode.name();
            redo();
        }

        virtual void redo() {
            mNode.setName(mNextName);
            mItem.setText(kItemColumn, mNextName);
        }

        virtual void undo() {
            mNode.setName(mPrevName);
            mItem.setText(kItemColumn, mPrevName);
        }
    };

    if (mActionItem) {
        this->closePersistentEditor(mActionItem, kItemColumn);

        obj::Item* objItem = obj::Item::cast(mActionItem);
        if (objItem) {
            core::ObjectNode& node = objItem->node();
            const QString newName = objItem->text(kItemColumn);
            if (node.name() != newName) {
                mProject->commandStack().push(new NameChanger(node, *mActionItem, newName));
            }
        }
        mActionItem = nullptr;
    }
}

bool ObjectTreeWidget::updateItemHeights(QTreeWidgetItem* aItem) {
    if (!aItem)
        return false;

    // cast to a objectnode's item
    obj::Item* objItem = obj::Item::cast(aItem);
    bool changed = false;

    if (objItem && !objItem->isTopNode()) {
        const int height = itemHeight(objItem->node());
        // update
        if (objItem->sizeHint(kItemColumn).height() != height) {
            objItem->setSizeHint(kItemColumn, QSize(kItemSize, height));
            changed = true;
        }
    }

    // recursive call
    const int childCount = aItem->childCount();
    for (int i = 0; i < childCount; ++i) {
        changed |= updateItemHeights(aItem->child(i));
    }
    return changed;
}

void ObjectTreeWidget::onThemeUpdated(theme::Theme& aTheme) {
    QFile stylesheet(aTheme.path() + "/stylesheet/standard.ssa");
    if (stylesheet.open(QIODevice::ReadOnly | QIODevice::Text)) {
        this->setStyleSheet(QTextStream(&stylesheet).readAll());
    }
}

//-------------------------------------------------------------------------------------------------
void ObjectTreeWidget::onTimeLineModified(core::TimeLineEvent& aEvent, bool) {
    auto type = aEvent.type();
    if (type != core::TimeLineEvent::Type_PushKey && type != core::TimeLineEvent::Type_RemoveKey) {
        return;
    }

    // update height of items in proportion to the key type count
    if (updateItemHeights(this->topLevelItem(0))) {
        notifyViewUpdated();
    }
}

void ObjectTreeWidget::onItemChanged(QTreeWidgetItem* aItem, int aColumn) {
#if 0
    if (aColumn == kItemColumn)
    {
        this->closePersistentEditor(aItem, aColumn);
    }
#else
    // is this ok?
    (void)aItem;
    (void)aColumn;
    endRenameEditor();
#endif
}

void ObjectTreeWidget::onItemClicked(QTreeWidgetItem* aItem, int aColumn) {
    endRenameEditor();

    obj::Item* objItem = obj::Item::cast(aItem);
    if (aColumn == kItemColumn && objItem && !objItem->isTopNode()) {
        if (mProject) {
            const bool isVisible = objItem->checkState(kItemColumn) == Qt::Checked;
            objItem->node().setVisibility(isVisible);
            onVisibilityUpdated();
        }
    }
}

void ObjectTreeWidget::onItemDoubleClicked(QTreeWidgetItem* aItem, int aColumn) {
    obj::Item* objItem = obj::Item::cast(aItem);
    if (aColumn != kItemColumn || !objItem || objItem->isTopNode())
        return;

    mActionItem = aItem;
    openPersistentEditor(aItem, kItemColumn);
    editItem(aItem, kItemColumn);
}

void ObjectTreeWidget::onItemCollapsed(QTreeWidgetItem* aItem) {
    (void)aItem;
    endRenameEditor();

    notifyViewUpdated();
}

void ObjectTreeWidget::onItemExpanded(QTreeWidgetItem* aItem) {
    (void)aItem;
    endRenameEditor();

    notifyViewUpdated();
}

void ObjectTreeWidget::onItemSelectionChanged() {
    core::ObjectNode* representNode = findSelectingRepresentNode();
    onSelectionChanged(representNode);
}

void ObjectTreeWidget::onContextMenuRequested(const QPoint& aPos) {
    endRenameEditor();

    mActionItem = this->itemAt(aPos);
    if (mActionItem) {
        obj::Item* objItem = obj::Item::cast(mActionItem);
        QMenu menu(this);

        if (objItem && !objItem->isTopNode()) {
            mSlimAction->setText(objItem->node().isSlimmedDown() ? tr("Enlarge") : tr("Contract"));
            menu.addAction(mSlimAction);
            menu.addSeparator();
        }
        menu.addAction(mRenameAction);
        menu.addSeparator();
        menu.addAction(mObjectAction);
        menu.addAction(mFolderAction);

        {
            if (objItem && objItem->node().parent()) {
                menu.addSeparator();
                menu.addAction(mImportPSDSequenceAction);
                menu.addAction(mExportCurrentFrameAction);
                menu.addSeparator();
                menu.addAction(mPasteAction);
                menu.addSeparator();
                menu.addAction(mDeleteAction);
            }
        }

        menu.exec(this->mapToGlobal(aPos));
    }
}

void ObjectTreeWidget::onImportPSDSequenceTriggered(bool) {
    obj::Item* item = obj::Item::cast(mActionItem);
    if (!mProject || !item || item->isTopNode())
        return;

    const QString filePath = QFileDialog::getOpenFileName(
        this, tr("Import sequence from PSD"), QString(), tr("Photoshop files (*.psd)")
    );
    if (filePath.isEmpty())
        return;

    std::ifstream file(filePath.toLocal8Bit(), std::ios::binary);
    if (file.fail()) {
        QMessageBox::warning(this, tr("PSD file error"), tr("The selected PSD file could not be opened."));
        return;
    }

    img::PSDReader reader(file);
    if (reader.resultCode() != img::PSDReader::ResultCode_Success) {
        const QString message = QString::fromStdString(reader.resultMessage());
        QMessageBox::warning(this, tr("PSD parse error"), message);
        return;
    }
    file.close();

    std::unique_ptr<img::PSDFormat>& format = reader.format();
    if (format->header().mode != img::PSDFormat::ColorMode_RGB || format->header().depth != 8) {
        QMessageBox::warning(
            this, tr("Unsupported PSD format"), tr("Only 8-bit RGB PSD files can be imported as image sequences.")
        );
        return;
    }

    std::vector<PSDSequenceLayer> layers = collectVisiblePSDSequenceLayers(*format);
    if (layers.empty()) {
        QMessageBox::information(this, tr("Import sequence from PSD"), tr("No visible raster layers were found."));
        return;
    }

    PSDSequenceOrderDialog dialog(static_cast<int>(layers.size()), this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    if (!dialog.isTopToBottom())
        std::reverse(layers.begin(), layers.end());

    core::ObjectNode& contextNode = item->node();
    core::ObjectNode* parent = contextNode.parent();
    if (!parent || !parent->canHoldChild())
        return;

    QTreeWidgetItem* parentItem = mActionItem->parent();
    if (!parentItem)
        return;
    const int itemIndex = parentItem->indexOfChild(item);
    const int nodeIndex = parent->children().indexOf(&contextNode);
    if (itemIndex < 0 || nodeIndex < 0)
        return;

    const QString baseName = QFileInfo(filePath).completeBaseName().isEmpty()
        ? tr("PSD Sequence")
        : QFileInfo(filePath).completeBaseName();
    auto* topNode = mProject->objectTree().topNode();
    QSet<QString> existingNames;
    if (topNode) {
        existingNames.insert(topNode->name());
        core::ObjectNode::Iterator iterator(topNode);
        while (iterator.hasNext()) {
            existingNames.insert(iterator.next()->name());
        }
    }
    QString layerName = baseName;
    int suffix = 1;
    while (existingNames.contains(layerName))
        layerName = baseName + QString::number(suffix++);

    auto resourceTree = new img::ResourceNode("topnode");
    std::vector<img::ResourceNode*> resources;
    std::vector<QRect> imageRects;
    resources.reserve(layers.size());
    imageRects.reserve(layers.size());
    const img::PSDFormat::Header& header = format->header();
    for (const PSDSequenceLayer& source : layers) {
        auto image = img::Util::createTextureImage(header, *source.layer);
        for (size_t alphaIndex = 3; alphaIndex < image.first.size; alphaIndex += 4) {
            image.first.data[alphaIndex] =
                static_cast<uint8>((image.first.data[alphaIndex] * source.layer->opacity) / 255);
        }
        auto resource = new img::ResourceNode(source.name);
        resource->data().setPos(image.second.topLeft());
        resource->data().setIsLayer(true);
        resource->data().grabImage(image.first, image.second.size(), img::Format_RGBA8);
        resourceTree->children().pushBack(resource);
        resources.push_back(resource);
        imageRects.push_back(image.second);
    }
    mProject->resourceHolder().pushImageTree(*resourceTree, filePath);

    const QSize canvasSize(static_cast<int>(header.width), static_cast<int>(header.height));
    const int startFrame = mProject->currentTimeInfo().frame.get();
    const int newMaxFrame = std::max(mProject->attribute().maxFrame(), startFrame + static_cast<int>(layers.size()) - 1);
    const int oldMaxFrame = mProject->attribute().maxFrame();
    const float depth = contextNode.initialDepth() + 1.0f;
    const QVector2D parentOffset = parent->parent() && parent->initialRect().isValid()
        ? QVector2D(parent->initialRect().center())
        : QVector2D();
    const QVector2D layerPosition = QVector2D(canvasSize.width() * 0.5f, canvasSize.height() * 0.5f) - parentOffset;

    auto newLayer = new core::LayerNode(layerName, mProject->objectTree().shaderHolder());
    newLayer->setVisibility(true);
    newLayer->setInitialRect(QRect(QPoint(), canvasSize));
    newLayer->setDefaultPosture(layerPosition);
    newLayer->setDefaultDepth(depth);
    newLayer->setDefaultOpacity(1.0f);

    auto& shaderHolder = mProject->objectTree().shaderHolder();
    shaderHolder.reserveShaders(img::BlendMode_Normal);
    shaderHolder.reserveHSVShaders();
    shaderHolder.reserveGridShader();
    shaderHolder.reserveClipperShaders();

    const auto setImageOffset = [&](core::ImageKey* aKey, int aIndex) {
        aKey->setImageOffset(
            QVector2D(imageRects[aIndex].topLeft()) -
            QVector2D(canvasSize.width() * 0.5f, canvasSize.height() * 0.5f)
        );
    };
    {
        cmnd::ScopedMacro macro(mProject->commandStack(), tr("Import PSD sequence"));
        auto treeNotifier = new core::ObjectTreeNotifier(*mProject);
        treeNotifier->event().setType(core::ObjectTreeEvent::Type_Add);
        treeNotifier->event().pushTarget(parent, *newLayer);
        macro.grabListener(treeNotifier);
        macro.grabListener(new obj::RestructureNotifier(*this));

        mProject->commandStack().push(new cmnd::GrabNewObject<core::LayerNode>(newLayer));
        mProject->commandStack().push(
            new cmnd::InsertTree<core::ObjectNode>(&(parent->children()), nodeIndex, newLayer)
        );

        auto itemPtr = createFileItem(*newLayer);
        mProject->commandStack().push(new cmnd::GrabNewObject<obj::Item>(itemPtr));
        mProject->commandStack().push(new obj::InsertItem(*parentItem, itemIndex, *itemPtr));

        auto timeLineNotifier = new ctrl::TimeLineUtil::Notifier(*mProject);
        timeLineNotifier->event().setType(core::TimeLineEvent::Type_PushKey);
        for (size_t i = 0; i < resources.size(); ++i) {
            const int frame = startFrame + static_cast<int>(i);
            auto imageKey = new core::ImageKey();
            imageKey->setImage(resources[i]->handle());
            imageKey->resetGridMesh();
            setImageOffset(imageKey, static_cast<int>(i));
            mProject->commandStack().push(new cmnd::GrabNewObject<core::ImageKey>(imageKey));
            mProject->commandStack().push(
                newLayer->timeLine()->createPusher(core::TimeKeyType_Image, frame, imageKey)
            );
            timeLineNotifier->event().pushTarget(*newLayer, core::TimeKeyType_Image, frame);
        }
        macro.grabListener(timeLineNotifier);

        if (newMaxFrame != oldMaxFrame) {
            core::Project* project = mProject.get();
            mProject->commandStack().push(new cmnd::Delegatable(
                [=]() {
                    project->attribute().setMaxFrame(newMaxFrame);
                    auto event = core::ProjectEvent::maxFrameChangeEvent(*project);
                    project->onProjectAttributeModified(event, false);
                    if (mViaPoint.mainMenuBar()) {
                        mViaPoint.mainMenuBar()->onProjectAttributeUpdated();
                        mViaPoint.mainMenuBar()->onVisualUpdated();
                    }
                },
                [=]() {
                    project->attribute().setMaxFrame(oldMaxFrame);
                    auto event = core::ProjectEvent::maxFrameChangeEvent(*project);
                    project->onProjectAttributeModified(event, true);
                    if (mViaPoint.mainMenuBar()) {
                        mViaPoint.mainMenuBar()->onProjectAttributeUpdated();
                        mViaPoint.mainMenuBar()->onVisualUpdated();
                    }
                }
            ));
        }
    }
}

void ObjectTreeWidget::onExportCurrentFrameTriggered(bool) {
    obj::Item* item = obj::Item::cast(mActionItem);
    if (!mProject || !item || item->isTopNode())
        return;

    QFileDialog dialog(this, tr("Export current frame"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter(tr("PNG image (*.png)"));
    dialog.setDefaultSuffix("png");
    dialog.selectFile(item->node().name() + ".png");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return;

    const QString filePath = dialog.selectedFiles().first();
    ctrl::Exporter exporter(*mProject);
    const ctrl::Exporter::Result result = [&]() {
        VisibilityRestore visibility(mProject->objectTree(), item->node());
        return exporter.executeCurrentFrame(filePath);
    }();

    if (!result) {
        QMessageBox::warning(this, tr("Export Error"), result.message);
    }
}

void ObjectTreeWidget::onSlimActionTriggered(bool) {
    if (mActionItem) {
        obj::Item* objItem = obj::Item::cast(mActionItem);
        if (objItem && !objItem->isTopNode()) {
            objItem->node().setSlimDown(!objItem->node().isSlimmedDown());

            if (updateItemHeights(this->topLevelItem(0))) {
                notifyViewUpdated();
            }
        }
    }
}

void ObjectTreeWidget::onRenameActionTriggered(bool) {
    if (mActionItem) {
        obj::Item* item = obj::Item::cast(mActionItem);
        if (item && !item->isTopNode()) {
            this->openPersistentEditor(mActionItem, kItemColumn);
            this->editItem(mActionItem, kItemColumn);
        }
    }
}

int extractIntFromStr(QString str) {
    QRegExp regex = QRegExp("-?\\b\\d+(?:\\.\\d+)?\\b");
    regex.indexIn(str);
    return regex.capturedTexts()[0].toInt();
}

void ObjectTreeWidget::onPasteActionTriggered(bool) {
    if (!mActionItem) {
        return;
    }
    if (!obj::Item::cast(mActionItem)) {
        return;
    }
    obj::Item* objItem = obj::Item::cast(mActionItem);
    bool objIsFolder = objItem->childCount() != 0;
    auto pasteReturnVal = mEditor->pasteCbKeys(objItem, mProject->pointee(), objIsFolder);
    // Result handler
    QStringList returnVal = pasteReturnVal.split("\n");
    int successNum = extractIntFromStr(returnVal.first());
    bool aKeyErrored = returnVal.size() > 1;
    QStringList errors = returnVal.filter("Error");
    QStringList nullLogs = returnVal.filter(QRegExp("^(?!.*[\\d:])[^\\n]*$"));
    auto keyTypeErrors = returnVal.filter("Key types errored");
    auto keys = mEditor->getTypesFromCb(mProject->pointee());

    QMessageBox box;
    if (successNum != 0) {
        if (!aKeyErrored) {
            box.setText(tr("Successfully pasted ") + QString::number(successNum) + tr(" keys."));
        } else {
            box.setText(
                tr("Successfully pasted ") + QString::number(successNum) + tr(" keys.\n") +
                QString::number(errors.size()) + tr(" error(s) have been detected.\nThe log is available bellow.")
            );
        }
    } else {
        box.setText(tr("Failed to paste key(s)"));
        if (!aKeyErrored) {
            box.setDetailedText(
                tr("Clipboard does not contain valid JSON information or timeline already has a key in the same frame.")
            );
        }
    }
    if (aKeyErrored && errors.size() != 0 && nullLogs.size() != 0 && keyTypeErrors.size() != 0) {
        QString errorLog;
        errorLog.append("--- Error log ---\n");
        errorLog.append(errors.begin().i->t());
        errorLog.append("\n-----\n");
        errorLog.append(nullLogs.begin().i->t());
        errorLog.append("\n-----\n");
        errorLog.append(keyTypeErrors.begin().i->t());
        errorLog.append("\n-----\n");
        box.setDetailedText(errorLog);
    }


    if (successNum != 0) {
        // It doesn't work without this for some godforsaken reason.
        for (int x = 0; x < keys.size(); x++) {
            if (objItem->node().timeLine()->hasTimeKey(core::TimeKeyType_Image, keys[x]->frame())) {
                auto key = ((const core::ImageKey*)&keys[x]);
                ctrl::TimeLineUtil::assignImageKeyCellSize(
                    *mProject, objItem->node(), keys[x]->frame(), key->data().gridMesh().cellSize()
                );
            }
        }
    }
    if (box.text().isNull()) {
        box.setText(tr("Failed to paste key(s)"));
    }
    if (box.detailedText().isNull() && successNum == 0) {
        box.setDetailedText(tr("Timeline has a key in the same frame."));
    }
    box.exec();
}

void ObjectTreeWidget::onObjectActionTriggered(bool) {
    if (mActionItem) {
        obj::Item* objItem = obj::Item::cast(mActionItem);

        core::ObjectNode* parent = nullptr;
        int index = -1;
        float depth = 0.0f;

        QTreeWidgetItem* parentItem = nullptr;
        int itemIndex = -1;

        // top node
        if (!objItem || objItem->isTopNode()) {
            parent = mProject->objectTree().topNode();
            XC_PTR_ASSERT(parent);

            index = static_cast<int>(parent->children().size());
            if (index > 0) {
                auto prevNode = parent->children().back();
                depth = prevNode->initialDepth() - 1.0f;
            }
            parentItem = mActionItem;
            itemIndex = parentItem->childCount();
        } else // sub node
        {
            auto prevNode = &(objItem->node());
            depth = prevNode->initialDepth() + 1.0f;

            parent = prevNode->parent();
            if (!parent)
                return;

            index = parent->children().indexOf(prevNode);
            if (index < 0)
                return;

            parentItem = mActionItem->parent();
            if (!parentItem)
                return;

            itemIndex = parentItem->indexOfChild(objItem);
            if (itemIndex < 0)
                return;
        }

        // show resource dialog
        QScopedPointer<ResourceDialog> dialog(new ResourceDialog(mViaPoint, true, this));
        dialog->setProject(mProject.get());
        dialog->exec();

        // create command
        if (dialog->hasValidNode()) {
            int node_count = dialog->nodeList().count();
            for (int i = 0; i < node_count; i++) {
                // get resource
                auto resNode = dialog->nodeList().at(i);
                if (!resNode)
                    return;
                XC_ASSERT(resNode->data().hasImage());

                // create node
                core::LayerNode* ptr =
                    new core::LayerNode(resNode->data().identifier(), mProject->objectTree().shaderHolder());
                ptr->setVisibility(true);
                ptr->setInitialRect(resNode->data().rect());
                ptr->setDefaultImage(resNode->handle());
                const QVector2D parentOffset = parent->parent() && parent->initialRect().isValid()
                    ? util::MathUtil::getCenter(parent->initialRect())
                    : QVector2D();
                ptr->setDefaultPosture(resNode->data().center() - parentOffset);
                ptr->setDefaultDepth(depth);
                ptr->setDefaultOpacity(1.0f); // @todo support default opacity


                cmnd::ScopedMacro macro(mProject->commandStack(), CmndName::tr("Create a layer"));
                // notifier
                {
                    auto coreNotifier = new core::ObjectTreeNotifier(*mProject);
                    coreNotifier->event().setType(core::ObjectTreeEvent::Type_Add);
                    coreNotifier->event().pushTarget(parent, *ptr);
                    macro.grabListener(coreNotifier);
                }
                macro.grabListener(new obj::RestructureNotifier(*this));

                // create commands
                mProject->commandStack().push(new cmnd::GrabNewObject<core::LayerNode>(ptr));
                mProject->commandStack().push(new cmnd::InsertTree<core::ObjectNode>(&(parent->children()), index, ptr)
                );

                // create gui commands
                auto itemPtr = createFileItem(*ptr);
                mProject->commandStack().push(new cmnd::GrabNewObject<obj::Item>(itemPtr));
                mProject->commandStack().push(new obj::InsertItem(*parentItem, itemIndex, *itemPtr));
            }
        }
    }
}

void ObjectTreeWidget::onFolderActionTriggered(bool) {
    if (mActionItem) {
        obj::Item* objItem = obj::Item::cast(mActionItem);

        core::ObjectNode* parent = nullptr;
        int index = -1;
        float depth = 0.0f;

        QTreeWidgetItem* parentItem = nullptr;
        int itemIndex = -1;

        // top node
        if (!objItem || objItem->isTopNode()) {
            parent = mProject->objectTree().topNode();
            XC_PTR_ASSERT(parent);

            index = static_cast<int>(parent->children().size());
            if (index > 0) {
                auto prevNode = parent->children().back();
                depth = prevNode->initialDepth() - 1.0f;
            }
            parentItem = mActionItem;
            itemIndex = parentItem->childCount();
        } else // sub node
        {
            auto prevNode = &(objItem->node());
            depth = prevNode->initialDepth() + 1.0f;

            parent = prevNode->parent();
            if (!parent)
                return;

            index = parent->children().indexOf(prevNode);
            if (index < 0)
                return;

            parentItem = mActionItem->parent();
            if (!parentItem)
                return;

            itemIndex = parentItem->indexOfChild(objItem);
            if (itemIndex < 0)
                return;
        }

        // create command
        {
            cmnd::ScopedMacro macro(mProject->commandStack(), CmndName::tr("create a folder object"));

            // create node
            core::FolderNode* ptr = new core::FolderNode("folder0");
            ptr->setDefaultPosture(QVector2D());
            ptr->setDefaultDepth(depth);
            ptr->setDefaultOpacity(1.0f); // @todo support default opacity

            // notifier
            {
                auto coreNotifier = new core::ObjectTreeNotifier(*mProject);
                coreNotifier->event().setType(core::ObjectTreeEvent::Type_Add);
                coreNotifier->event().pushTarget(parent, *ptr);
                macro.grabListener(coreNotifier);
            }
            macro.grabListener(new obj::RestructureNotifier(*this));

            // push commands
            mProject->commandStack().push(new cmnd::GrabNewObject<core::FolderNode>(ptr));
            mProject->commandStack().push(new cmnd::InsertTree<core::ObjectNode>(&(parent->children()), index, ptr));

            // push gui item commands
            auto itemPtr = createFolderItem(*ptr);
            mProject->commandStack().push(new cmnd::GrabNewObject<obj::Item>(itemPtr));
            mProject->commandStack().push(new obj::InsertItem(*parentItem, itemIndex, *itemPtr));
        }
    }
}

void ObjectTreeWidget::onDeleteActionTriggered(bool) {
    if (mActionItem) {
        obj::Item* objItem = obj::Item::cast(mActionItem);
        if (!objItem || objItem->isTopNode())
            return;

        core::ObjectNode& node = objItem->node();

        core::ObjectNode* parent = node.parent();
        if (!parent)
            return;

        QTreeWidgetItem* parentItem = mActionItem->parent();
        if (!parentItem)
            return;

        const int itemIndex = parentItem->indexOfChild(objItem);
        if (itemIndex < 0)
            return;

        // delete command
        {
            cmnd::ScopedMacro macro(mProject->commandStack(), CmndName::tr("Delete object"));
            {
                auto coreNotifier = new core::ObjectTreeNotifier(*mProject);
                coreNotifier->event().setType(core::ObjectTreeEvent::Type_Delete);
                coreNotifier->event().pushTarget(parent, node);
                macro.grabListener(coreNotifier);
            }
            macro.grabListener(new obj::RestructureNotifier(*this));

            // delete node
            mProject->commandStack().push(mProject->objectTree().createNodeDeleter(node));

            // delete item
            mProject->commandStack().push(new obj::RemoveItem(*parentItem, itemIndex, *objItem));
            mProject->commandStack().push(new cmnd::GrabDeleteObject<obj::Item>(objItem));
        }
    }
}

//-------------------------------------------------------------------------------------------------
void ObjectTreeWidget::paintEvent(QPaintEvent* aEvent) {
    QTreeWidget::paintEvent(aEvent);

    if (mDragIndex.isValid()) {
        QPainter painter(this->viewport());

        const QTreeWidgetItem* item = this->itemFromIndex(mDragIndex);
        QRect itemRect = this->visualItemRect(item);

        const QBrush kBrush(QColor(140, 140, 140, 80));
        const QBrush kPenBrush(QColor(100, 100, 100, 200));
        painter.setBrush(kBrush);
        painter.setPen(QPen(kPenBrush, 1));

        QPoint pos;
        if (mDropIndicatorPos == QAbstractItemView::AboveItem) {
            pos = itemRect.topLeft();
            painter.drawLine(pos, pos + QPoint(itemRect.width(), 0));
        } else if (mDropIndicatorPos == QAbstractItemView::OnItem) {
            pos = QPoint(itemRect.left(), itemRect.center().y());
            painter.drawRect(itemRect);
        } else if (mDropIndicatorPos == QAbstractItemView::BelowItem) {
            pos = QPoint(itemRect.left(), itemRect.bottom() + 1);
            painter.drawLine(pos, pos + QPoint(itemRect.width(), 0));
        }
        QPolygon arrow;
        arrow.push_back(pos);
        arrow.push_back(pos + QPoint(-6, -4));
        arrow.push_back(pos + QPoint(-6, +4));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.drawConvexPolygon(arrow);
        painter.end();
    }
}

void ObjectTreeWidget::showEvent(QShowEvent* aEvent) {
    QTreeWidget::showEvent(aEvent);

    if (this->horizontalScrollBar()) {
        this->setViewportMargins(0, 0, 0, this->horizontalScrollBar()->sizeHint().height());
    }
}

void ObjectTreeWidget::dragMoveEvent(QDragMoveEvent* aEvent) {
    QPoint cheatPos = aEvent->pos();
    mDragIndex = cheatDragDropPos(cheatPos);

    QDragMoveEvent dummyEvent(
        cheatPos,
        aEvent->dropAction(),
        aEvent->mimeData(),
        aEvent->mouseButtons(),
        aEvent->keyboardModifiers(),
        aEvent->type()
    );
    QTreeWidget::dragMoveEvent(&dummyEvent);

    if (!dummyEvent.isAccepted()) {
        mDragIndex = QModelIndex();
        mDropIndicatorPos = QTreeWidget::DropIndicatorPosition();
        aEvent->ignore();
    } else {
        aEvent->accept();
        mDropIndicatorPos = this->dropIndicatorPosition();
    }
}

void ObjectTreeWidget::dropEvent(QDropEvent* aEvent) {
    mDragIndex = QModelIndex();
    QPoint cheatPos = aEvent->pos();
    cheatDragDropPos(cheatPos);
    QDropEvent dummyEvent(
        cheatPos,
        aEvent->dropAction(),
        aEvent->mimeData(),
        aEvent->mouseButtons(),
        aEvent->keyboardModifiers(),
        aEvent->type()
    );
    QModelIndex cursorIndex = this->indexAt(aEvent->pos());

    if (this->visualRect(cursorIndex).contains(aEvent->pos())) {
        mRemovedPositions.clear();
        mInsertedPositions.clear();

        // begin move
        mStoreInsert = true;
        QTreeWidget::dropEvent(&dummyEvent);
        mStoreInsert = false;

        // finalize move command
        if (mMacroScope) {
            // item mover
            mProject->commandStack().push(new obj::MoveItems(*this, mRemovedPositions, mInsertedPositions));

            // node mover
            mProject->commandStack().push(mProject->objectTree().createNodesMover(mRemovedPositions, mInsertedPositions)
            );

            mMacroScope->grabListener(new obj::RestructureNotifier(*this));
            mMacroScope.destruct();
        }
    } else {
        aEvent->ignore();
    }
}

void ObjectTreeWidget::rowsAboutToBeRemoved(const QModelIndex& aParent, int aStart, int aEnd) {
    if (mStoreInsert) {
        XC_ASSERT(aStart == aEnd);
        QTreeWidgetItem* item = this->itemFromIndex(aParent.model()->index(aStart, kItemColumn, aParent));
        util::TreePos removePos(this->indexFromItem(item));
        XC_ASSERT(removePos.isValid());
        // qDebug() << "remove"; removePos.dump();

        mRemovedPositions.push_back(removePos);

        // firstly, create macro
        if (mProject && !mMacroScope) {
            mObjTreeNotifier = new core::ObjectTreeNotifier(*mProject);
            mObjTreeNotifier->event().setType(core::ObjectTreeEvent::Type_Move);

            mMacroScope.construct(mProject->commandStack(), CmndName::tr("Move object"));
            mMacroScope->grabListener(mObjTreeNotifier);
        }
        // record target
        if (mMacroScope) {
            auto objItem = obj::Item::cast(item);
            if (objItem) {
                core::ObjectNode& node = objItem->node();
                mObjTreeNotifier->event().pushTarget(node.parent(), node);
                // qDebug() << "node" << node.name() << (node.parent() ? node.parent()->name() : "");
            }
        }
    }
    QTreeWidget::rowsAboutToBeRemoved(aParent, aStart, aEnd);
}

void ObjectTreeWidget::rowsInserted(const QModelIndex& aParent, int aStart, int aEnd) {
    if (mStoreInsert) {
        XC_ASSERT(aStart == aEnd);
        QTreeWidgetItem* item = this->itemFromIndex(aParent.model()->index(aStart, kItemColumn, aParent));
        util::TreePos insertPos(this->indexFromItem(item));
        XC_ASSERT(insertPos.isValid());
        // qDebug() << "insert"; insertPos.dump();

        mInsertedPositions.push_back(insertPos);
    }
    QTreeWidget::rowsInserted(aParent, aStart, aEnd);
}

void ObjectTreeWidget::scrollContentsBy(int aDx, int aDy) {
    QTreeWidget::scrollContentsBy(aDx, aDy);
    onScrollUpdated(scrollHeight());
}

void ObjectTreeWidget::enterEvent(QEvent* aEvent) {
    setFocus(Qt::MouseFocusReason);
    QTreeWidget::enterEvent(aEvent);
}

bool ObjectTreeWidget::eventFilter(QObject* aWatched, QEvent* aEvent) {
    if (aWatched == viewport() && aEvent->type() == QEvent::Enter)
        setFocus(Qt::MouseFocusReason);
    return QTreeWidget::eventFilter(aWatched, aEvent);
}

void ObjectTreeWidget::focusOutEvent(QFocusEvent* aEvent) {
    mSpacePressed = false;
    mPanningTimeline = false;
    QTreeWidget::focusOutEvent(aEvent);
}

void ObjectTreeWidget::keyPressEvent(QKeyEvent* aEvent) {
    if (aEvent->key() == Qt::Key_Space) {
        mSpacePressed = true;
        aEvent->accept();
        return;
    }
    QTreeWidget::keyPressEvent(aEvent);
}

void ObjectTreeWidget::keyReleaseEvent(QKeyEvent* aEvent) {
    if (aEvent->key() == Qt::Key_Space) {
        mSpacePressed = false;
        aEvent->accept();
        return;
    }
    QTreeWidget::keyReleaseEvent(aEvent);
}

void ObjectTreeWidget::mousePressEvent(QMouseEvent* aEvent) {
    if (aEvent->button() == Qt::LeftButton && mSpacePressed) {
        mPanningTimeline = true;
        mPanLastX = aEvent->pos().x();
        mPanStartY = aEvent->pos().y();

        QScrollBar* scrollBar = verticalScrollBar();
        QStyleOptionSlider option;
        option.initFrom(scrollBar);
        option.orientation = Qt::Vertical;
        option.minimum = scrollBar->minimum();
        option.maximum = scrollBar->maximum();
        option.sliderPosition = scrollBar->sliderPosition();
        option.sliderValue = scrollBar->value();
        option.singleStep = scrollBar->singleStep();
        option.pageStep = scrollBar->pageStep();
        option.subControls = QStyle::SC_All;
        option.upsideDown = (!scrollBar->invertedAppearance()) != scrollBar->invertedControls();
        const QRect slider = scrollBar->style()->subControlRect(
            QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, scrollBar
        );
        const QRect groove = scrollBar->style()->subControlRect(
            QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarGroove, scrollBar
        );
        mPanStartSliderTop = slider.top();
        mPanStartScrollValue = scrollBar->value();
        mPanSliderTravel = groove.height() - slider.height();
        aEvent->accept();
        return;
    }
    QTreeWidget::mousePressEvent(aEvent);
}

void ObjectTreeWidget::mouseMoveEvent(QMouseEvent* aEvent) {
    if (mPanningTimeline && (aEvent->buttons() & Qt::LeftButton)) {
        const int x = aEvent->pos().x();
        const int horizontalDelta = mPanLastX - x;
        if (horizontalDelta != 0) {
            onHorizontalPanRequested(horizontalDelta);
            mPanLastX = x;
        }

        QScrollBar* scrollBar = verticalScrollBar();
        QStyleOptionSlider option;
        option.initFrom(scrollBar);
        option.orientation = Qt::Vertical;
        option.minimum = scrollBar->minimum();
        option.maximum = scrollBar->maximum();
        option.sliderPosition = scrollBar->sliderPosition();
        option.sliderValue = scrollBar->value();
        option.singleStep = scrollBar->singleStep();
        option.pageStep = scrollBar->pageStep();
        option.subControls = QStyle::SC_All;
        const QRect groove = scrollBar->style()->subControlRect(
            QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarGroove, scrollBar
        );
        if (mPanSliderTravel > 0 && scrollBar->maximum() > scrollBar->minimum()) {
            const int requestedTop = mPanStartSliderTop + aEvent->pos().y() - mPanStartY;
            const int sliderTop = qBound(groove.top(), requestedTop, groove.top() + mPanSliderTravel);
            const int sliderOffset = sliderTop - mPanStartSliderTop;
            const qreal valueDelta = static_cast<qreal>(sliderOffset) *
                (scrollBar->maximum() - scrollBar->minimum()) / mPanSliderTravel;
            const int value = qBound(
                scrollBar->minimum(), mPanStartScrollValue + qRound(valueDelta), scrollBar->maximum()
            );
            scrollBar->setSliderPosition(value);
        }

        aEvent->accept();
        return;
    }
    QTreeWidget::mouseMoveEvent(aEvent);
}

void ObjectTreeWidget::mouseReleaseEvent(QMouseEvent* aEvent) {
    if (mPanningTimeline && aEvent->button() == Qt::LeftButton) {
        mPanningTimeline = false;
        aEvent->accept();
        return;
    }
    QTreeWidget::mouseReleaseEvent(aEvent);
}

void ObjectTreeWidget::resizeEvent(QResizeEvent* aEvent) {
    QTreeWidget::resizeEvent(aEvent);
    onScrollUpdated(scrollHeight());
}

void ObjectTreeWidget::scrollTo(const QModelIndex& aIndex, ScrollHint aHint) {
    // Avoided qt bug that QTreeView scroll incorrectly (in scrollTo, EnsureVisible).
    if (aHint == ScrollHint::EnsureVisible) {
        auto view = this->viewport()->rect();
        auto rect = this->visualRect(aIndex);
        if (view.top() <= rect.top() && rect.bottom() <= view.bottom()) {
            return; // nothing to do
        }
    }
    QTreeWidget::scrollTo(aIndex, aHint);
}

} // namespace gui
