#include <QMenu>
#include <QMessageBox>
#include <QActionGroup>
#include <QKeyEvent>
#include <QFocusEvent>
#include "core/TimeKeyExpans.h"
#include "gui/TimeLineEditorWidget.h"
#include "gui/MouseSetting.h"
#include "gui/obj/obj_Item.h"
#include "qapplication.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QClipboard>
#include <QMimeData>
#include <QPainter>
#include <QPolygonF>

namespace gui {
//-------------------------------------------------------------------------------------------------
TimeCursor::TimeCursor(QWidget* aParent):
    QWidget(aParent), mBodyColor(QColor(230, 230, 230, 180)), mEdgeColor(QColor(80, 80, 80, 180)) {
    this->setAutoFillBackground(false);
}

void TimeCursor::setCursorPos(const QPoint& aPos, int aHeight) {
    const QPoint range(5, 5);
    QRect rect;
    rect.setTopLeft(aPos - range);
    rect.setBottomRight(aPos + range + QPoint(0, aHeight));
    this->setGeometry(rect);
}

void TimeCursor::paintEvent(QPaintEvent* aEvent) {
    (void)aEvent;
    QPainter painter;
    painter.begin(this);

    const QPoint range(5, 5);
    const QBrush kBrushBody(mBodyColor);
    const QBrush kBrushEdge(mEdgeColor);

    painter.setPen(QPen(kBrushEdge, 1));
    painter.setBrush(kBrushBody);
    painter.drawLine(range + QPoint(0, range.y()), range + QPoint(0, this->geometry().height()));

    painter.setRenderHint(QPainter::Antialiasing);
    painter.drawEllipse(QPointF(range), range.x() - static_cast<qreal>(0.5f), range.y() - static_cast<qreal>(0.5f));

    painter.end();
}

QColor TimeCursor::edgeColor() const { return mEdgeColor; }

void TimeCursor::setEdgeColor(const QColor& cursorEdgeColor) { mEdgeColor = cursorEdgeColor; }

QColor TimeCursor::bodyColor() const { return mBodyColor; }

void TimeCursor::setBodyColor(const QColor& cursorBodyColor) { mBodyColor = cursorBodyColor; }

//-------------------------------------------------------------------------------------------------
TimeLineEditorWidget::TimeLineEditorWidget(ViaPoint& aViaPoint, QWidget* aParent):
    QWidget(aParent),
    mViaPoint(aViaPoint),
    mProject(),
    mTimeLineSlot(),
    mTreeRestructSlot(),
    mProjectAttrSlot(),
    mEditor(),
    mCamera(),
    mTimeCursor(this),
    mKeyCommandMap(*aViaPoint.keyCommandMap()),
    mCopyKey(),
    mPasteKey(),
    mDeleteKey(),
    mTargets(),
    mCopyTargets(),
    mPastePos(),
    mOnPasting(),
    mTimelineTheme(),
    mOnionSkinSettings(),
    mTimeLineBoundarySettings(),
    mDraggingFixedFlag(false),
    mDraggingPreviousFlag(false),
    mPanningTimeline(false),
    mSpacePressed(false),
    mLastPanPos() {
    mTimeCursor.show();

    mEditor.reset(new ctrl::TimeLineEditor());
    this->setFocusPolicy(Qt::StrongFocus);
    this->setMouseTracking(true);
    this->setContextMenuPolicy(Qt::CustomContextMenu);

    this->connect(this, &QWidget::customContextMenuRequested, this, &TimeLineEditorWidget::onContextMenuRequested);

    {
        mCopyKey = new QAction(tr("Copy key"), this);
        mCopyKey->connect(mCopyKey, &QAction::triggered, this, &TimeLineEditorWidget::onCopyKeyTriggered);

        mPasteKey = new QAction(tr("Paste key"), this);
        mPasteKey->connect(mPasteKey, &QAction::triggered, this, &TimeLineEditorWidget::onPasteKeyTriggered);

        mDeleteKey = new QAction(tr("Delete key"), this);
        mDeleteKey->connect(mDeleteKey, &QAction::triggered, this, &TimeLineEditorWidget::onDeleteKeyTriggered);

        mCopyToClipboard = new QAction(tr("Copy key to clipboard"), this);
        mCopyToClipboard->connect(
            mCopyToClipboard, &QAction::triggered, this, &TimeLineEditorWidget::onCopyCBTriggered
        );

        // This is as annoying as you think it is, but I'm too lazy to think of a better way to do this and since no
        // other easing functions will be supported this will do.
        mSelectEasing = new QMenu(tr("Change key(s) easing to..."), this);
        {
            auto* none = new QAction(tr("None"), this);
            auto* linear = new QAction(tr("Linear"), this);
            auto* sine = new QAction(tr("Sine"), this);
            auto* quad = new QAction(tr("Quad"), this);
            auto* cubic = new QAction(tr("Cubic"), this);
            auto* quart = new QAction(tr("Quart"), this);
            auto* quint = new QAction(tr("Quint"), this);
            auto* expo = new QAction(tr("Expo"), this);
            auto* circ = new QAction(tr("Circ"), this);
            auto* back = new QAction(tr("Back"), this);
            auto* elastic = new QAction(tr("Elastic"), this);
            auto* bounce = new QAction(tr("Bounce"), this);

            QVector<QAction*> easings{
            none, linear, sine, quad, cubic, quart, quint, expo, circ, back, elastic, bounce,
            };
            int x = 0;
            for(auto easing: easings) {
                mSelectEasing->addAction(easing);
                mSelectEasing->connect(easing, &QAction::triggered, [=, this] {
                    onSelectEasingTriggered(x);
                });
                x++;
            }
        }
        mSelectRange = new QMenu(tr("Change key(s) range to..."), this);
        {
            auto* in = new QAction(tr("In"), this);
            auto* out = new QAction(tr("Out"), this);
            auto* all = new QAction(tr("All"), this);

            QVector<QAction*> ranges{in, out, all};
            int x = 0;
            for (auto range: ranges) {
                mSelectRange->addAction(range);
                mSelectEasing->connect(range, &QAction::triggered, [=, this] {
                    onSelectRangeTriggered(x);
                });
                x++;
            }
        }

    }
    this->update();
    {
        auto key = mKeyCommandMap.get("Copy");
        if (key)
            key->invoker = [=]() {
                mTargets = core::TimeLineEvent();
                mEditor->retrieveFocusTargets(mTargets);
                mCopyKey->trigger();
            };
    }
    {
        auto key = mKeyCommandMap.get("Paste");
        if (key)
            key->invoker = [=]() {
                if (!mCopyTargets.targets().isEmpty()) {
                    mPastePos = this->mapFromGlobal(QCursor::pos());
                    ;
                    mPasteKey->trigger();
                }
            };
    }
    {
        auto key = mKeyCommandMap.get("Delete");
        if (key)
            key->invoker = [=]() {
                mTargets = core::TimeLineEvent();
                if (mEditor->retrieveFocusTargets(mTargets)) {
                    mDeleteKey->trigger();
                }
            };
    }
}

void TimeLineEditorWidget::setProject(core::Project* aProject) {
    if (mProject) {
        mProject->onTimeLineModified.disconnect(mTimeLineSlot);
        mProject->onTreeRestructured.disconnect(mTreeRestructSlot);
        mProject->onProjectAttributeModified.disconnect(mProjectAttrSlot);
    }

    if (aProject) {
        mProject = aProject->pointee();
        mTimeLineSlot = aProject->onTimeLineModified.connect(this, &TimeLineEditorWidget::onTimeLineModified);

        mTreeRestructSlot = aProject->onTreeRestructured.connect(this, &TimeLineEditorWidget::onTreeRestructured);

        mProjectAttrSlot =
            aProject->onProjectAttributeModified.connect(this, &TimeLineEditorWidget::onProjectAttributeModified);
    } else {
        mProject.reset();
    }

    mEditor->setProject(aProject);
    updateSize();
}

void TimeLineEditorWidget::setFrame(core::Frame aFrame) {
    mEditor->setFrame(aFrame);

    // particial rendering
    updateTimeCursorPos();
    update();
}

void TimeLineEditorWidget::setOnionSkinSettings(const OnionSkinSettings& aSettings) {
    mOnionSkinSettings = aSettings;
    update();
}

void TimeLineEditorWidget::setTimeLineBoundarySettings(const TimeLineBoundarySettings& aSettings) {
    mTimeLineBoundarySettings = aSettings;
    update();
}

core::Frame TimeLineEditorWidget::currentFrame() const { return mEditor->currentFrame(); }

int TimeLineEditorWidget::maxFrame() const { return mEditor->maxFrame(); }

int TimeLineEditorWidget::zoomValue() const { return mEditor->zoomValue(); }

void TimeLineEditorWidget::setZoomValue(int aValue) {
    mEditor->setZoomValue(aValue);
    updateSize();
}

void TimeLineEditorWidget::updateTimeCursorPos() {
    if (mCamera) {
        auto pos = mEditor->currentTimeCursorPos();
        mTimeCursor.setCursorPos(
            QPoint(pos.x(), pos.y() - static_cast<int>(mCamera->leftTopPos().y())), mCamera->screenHeight()
        );
    }
}

void TimeLineEditorWidget::updateCamera(const core::CameraInfo& aCamera) {
    mCamera = &aCamera;
    updateSize();
    updateTimeCursorPos();
}

void TimeLineEditorWidget::updateLines(QTreeWidgetItem* aTopNode) {
    mEditor->clearRows();

    if (!aTopNode || !aTopNode->isExpanded())
        return;

    for (int i = 0; i < aTopNode->childCount(); ++i) {
        updateLinesRecursive(aTopNode->child(i));
    }
    updateSize();
}

void TimeLineEditorWidget::updateLinesRecursive(QTreeWidgetItem* aItem) {
    if (!aItem)
        return;

    const bool isClosedFolder = !aItem->isExpanded() && aItem->childCount() > 0;
    obj::Item* objItem = obj::Item::cast(aItem);
    if (objItem && !objItem->isTopNode()) {
        int screenTop = mCamera ? static_cast<int>(-mCamera->leftTopPos().y()) : 0;

        const QRect vrect = objItem->visualRect();
        const int t = vrect.top() + screenTop;
        const int b = vrect.bottom() + screenTop;

        mEditor->pushRow(&objItem->node(), util::Range(t, b), isClosedFolder);
    }

    if (!aItem->isExpanded())
        return;

    for (int i = 0; i < aItem->childCount(); ++i) {
        updateLinesRecursive(aItem->child(i));
    }
    updateSize();
}

void TimeLineEditorWidget::updateLineSelection(core::ObjectNode* aRepresent) {
    mEditor->updateRowSelection(aRepresent);
    this->update();
}

bool TimeLineEditorWidget::updateCursor(const core::AbstractCursor& aCursor) {
    ctrl::TimeLineEditor::UpdateFlags flags = mEditor->updateCursor(aCursor);

    if (flags & ctrl::TimeLineEditor::UpdateFlag_ModView) {
        updateTimeCursorPos();
        this->update();
    }
    return (flags & ctrl::TimeLineEditor::UpdateFlag_ModFrame);
}

void TimeLineEditorWidget::updateWheel(QWheelEvent* aEvent) {
    updateZoom(aEvent->angleDelta().y(), mViaPoint.mouseSetting().invertTimeLineScaling);
}

void TimeLineEditorWidget::updateZoom(int aDelta, bool aInvertScaling) {
    mEditor->updateWheel(aDelta, aInvertScaling);
    updateSize();
}

void TimeLineEditorWidget::updateSize() {
    // get inner size
    // add enough margin to coordinate height with ObjectTreeWidget.
    QSize size = mEditor->modelSpaceSize() + QSize(0, 128);

    if (mCamera) {
        const QSize camsize = mCamera->screenSize();
        if (size.width() < camsize.width())
            size.setWidth(camsize.width());
        if (size.height() < camsize.height())
            size.setHeight(camsize.height());
    }
    this->resize(size);
    this->update();
}

void TimeLineEditorWidget::updateProjectAttribute() {
    mEditor->updateProjectAttribute();
    updateTimeCursorPos();
    updateSize();
}

void TimeLineEditorWidget::updateTheme(theme::Theme& aTheme) {
    Q_UNUSED(aTheme) // TODO
    mTimelineTheme.reset();
}
QSize TimeLineEditorWidget::getEditorSize() const {
    return mEditor->modelSpaceSize();
}

void TimeLineEditorWidget::paintEvent(QPaintEvent* aEvent) {
    QPainter painter;
    painter.begin(this);
    if (mCamera) {
        mEditor->render(painter, *mCamera, mTimelineTheme, aEvent->rect());
        drawTimeLineBoundaries(painter);
        drawOnionSkinMarkers(painter);
    }
    painter.end();
}

void TimeLineEditorWidget::drawTimeLineBoundaries(QPainter& aPainter) const {
    if (!mTimeLineBoundarySettings.hasStart && !mTimeLineBoundarySettings.hasEnd)
        return;

    const int maxFrame = qMax(0, mEditor->maxFrame());
    const int startFrame = qBound(
        0, mTimeLineBoundarySettings.hasStart ? mTimeLineBoundarySettings.startFrame : 0, maxFrame
    );
    const int endFrame = qBound(
        0, mTimeLineBoundarySettings.hasEnd ? mTimeLineBoundarySettings.endFrame : maxFrame, maxFrame
    );
    const qreal frameWidth = mEditor->frameToPixel(1) - mEditor->frameToPixel(0);
    const qreal startX = mEditor->frameToPixel(startFrame);
    const qreal endX = qMin<qreal>(width(), mEditor->frameToPixel(endFrame) + frameWidth);

    aPainter.save();
    aPainter.setPen(Qt::NoPen);
    aPainter.setBrush(QColor(0, 0, 0, 72));
    aPainter.drawRect(QRectF(0, 0, startX, height()));
    aPainter.drawRect(QRectF(endX, 0, width() - endX, height()));
    aPainter.setPen(QPen(QColor(255, 190, 64, 220), 2));
    aPainter.drawLine(QPointF(startX, 0), QPointF(startX, height()));
    aPainter.drawLine(QPointF(endX, 0), QPointF(endX, height()));
    aPainter.restore();
}

void TimeLineEditorWidget::drawOnionSkinMarkers(QPainter& aPainter) const {
    if (!mOnionSkinSettings.enabled || !mProject)
        return;

    const int frameCount = mEditor->maxFrame() + 1;
    if (frameCount <= 1)
        return;

    const int currentFrame = mEditor->currentFrame().get();
    if (mOnionSkinSettings.mode == OnionSkinMode::Fixed) {
        const auto drawFixedMarker = [&aPainter, this](int aFrame, const QColor& aColor) {
            const qreal x = mEditor->frameToPixel(aFrame);
            const qreal y =
                mEditor->currentTimeCursorPos().y() - static_cast<int>(mCamera->leftTopPos().y());
            QPolygonF diamond;
            diamond << QPointF(x, y - 5) << QPointF(x + 5, y) << QPointF(x, y + 5) << QPointF(x - 5, y);
            aPainter.setPen(QPen(aColor.darker(150), 1));
            aPainter.setBrush(aColor);
            aPainter.drawPolygon(diamond);
        };
        drawFixedMarker(
            qBound(0, mOnionSkinSettings.fixedPreviousFrame, frameCount - 1), mOnionSkinSettings.previousTint
        );
        drawFixedMarker(qBound(0, mOnionSkinSettings.fixedNextFrame, frameCount - 1), mOnionSkinSettings.nextTint);
        return;
    }

    const int previousCount = qMin(
        qBound(0, mOnionSkinSettings.previousFrameCount, OnionSkinSettings::kMaxFramesPerSide), frameCount - 1
    );
    const int nextCount = qMin(
        qBound(0, mOnionSkinSettings.nextFrameCount, OnionSkinSettings::kMaxFramesPerSide), frameCount - 1
    );
    const qreal cursorX = mEditor->frameToPixel(currentFrame);
    const auto drawMarker = [&aPainter, this, cursorX](int aFrame, const QColor& aColor) {
        const qreal x = mEditor->frameToPixel(aFrame);
        const qreal y =
            mEditor->currentTimeCursorPos().y() - static_cast<int>(mCamera->leftTopPos().y());
        QPolygonF markerPolygon;
        if (x < cursorX) {
            markerPolygon << QPointF(x - 5, y - 5) << QPointF(x + 1, y - 5) << QPointF(x + 5, y)
                          << QPointF(x + 1, y + 5) << QPointF(x - 5, y + 5);
        } else {
            markerPolygon << QPointF(x + 5, y - 5) << QPointF(x - 1, y - 5) << QPointF(x - 5, y)
                          << QPointF(x - 1, y + 5) << QPointF(x + 5, y + 5);
        }
        aPainter.setPen(QPen(aColor.darker(150), 1));
        aPainter.setBrush(aColor);
        aPainter.drawPolygon(markerPolygon);
    };

    for (int distance = previousCount; distance > 0; --distance) {
        const int frame = (currentFrame - distance + frameCount) % frameCount;
        drawMarker(frame, mOnionSkinSettings.previousTint);
    }
    for (int distance = nextCount; distance > 0; --distance) {
        const int frame = (currentFrame + distance) % frameCount;
        drawMarker(frame, mOnionSkinSettings.nextTint);
    }
}

void TimeLineEditorWidget::mousePressEvent(QMouseEvent* aEvent) {
    if (aEvent->button() == Qt::LeftButton && mSpacePressed && !isInTimeRuler(aEvent->pos())) {
        mPanningTimeline = true;
        mLastPanPos = aEvent->pos();
        aEvent->accept();
        return;
    }

    if (aEvent->button() == Qt::LeftButton && (aEvent->modifiers() & Qt::AltModifier) &&
        mOnionSkinSettings.enabled && mOnionSkinSettings.mode == OnionSkinMode::Fixed &&
        isInTimeRuler(aEvent->pos())) {
        const int frameCount = mEditor->maxFrame() + 1;
        if (frameCount > 1) {
            const int previousFrame = qBound(0, mOnionSkinSettings.fixedPreviousFrame, frameCount - 1);
            const int nextFrame = qBound(0, mOnionSkinSettings.fixedNextFrame, frameCount - 1);
            const int previousDistance = qAbs(aEvent->pos().x() - mEditor->frameToPixel(previousFrame));
            const int nextDistance = qAbs(aEvent->pos().x() - mEditor->frameToPixel(nextFrame));
            if (qMin(previousDistance, nextDistance) <= 8) {
                mDraggingFixedFlag = true;
                mDraggingPreviousFlag = previousDistance <= nextDistance;
                aEvent->accept();
                return;
            }
        }
    }
    QWidget::mousePressEvent(aEvent);
}

void TimeLineEditorWidget::mouseMoveEvent(QMouseEvent* aEvent) {
    if (mPanningTimeline && (aEvent->buttons() & Qt::LeftButton)) {
        static const int kPanDeadZone = 3;
        const QPoint pos = aEvent->pos();
        QPoint delta;
        const int deltaX = mLastPanPos.x() - pos.x();
        const int deltaY = mLastPanPos.y() - pos.y();
        if (qAbs(deltaX) >= kPanDeadZone) {
            delta.setX(deltaX);
            mLastPanPos.setX(pos.x());
        }
        if (qAbs(deltaY) >= kPanDeadZone) {
            delta.setY(deltaY);
            mLastPanPos.setY(pos.y());
        }
        if (!delta.isNull())
            onPanRequested(delta);
        aEvent->accept();
        return;
    }
    if (mDraggingFixedFlag && (aEvent->buttons() & Qt::LeftButton) && (aEvent->modifiers() & Qt::AltModifier)) {
        setOnionSkinFlag(mDraggingPreviousFlag, mEditor->pixelToFrame(aEvent->pos().x()));
        aEvent->accept();
        return;
    }
    QWidget::mouseMoveEvent(aEvent);
}

void TimeLineEditorWidget::mouseReleaseEvent(QMouseEvent* aEvent) {
    if (mPanningTimeline && aEvent->button() == Qt::LeftButton) {
        mPanningTimeline = false;
        aEvent->accept();
        return;
    }
    if (mDraggingFixedFlag && aEvent->button() == Qt::LeftButton) {
        mDraggingFixedFlag = false;
        aEvent->accept();
        return;
    }
    QWidget::mouseReleaseEvent(aEvent);
}

void TimeLineEditorWidget::enterEvent(QEvent* aEvent) {
    setFocus(Qt::MouseFocusReason);
    QWidget::enterEvent(aEvent);
}

void TimeLineEditorWidget::focusOutEvent(QFocusEvent* aEvent) {
    mSpacePressed = false;
    mPanningTimeline = false;
    QWidget::focusOutEvent(aEvent);
}

void TimeLineEditorWidget::keyPressEvent(QKeyEvent* aEvent) {
    if (aEvent->key() == Qt::Key_Space) {
        mSpacePressed = true;
        aEvent->accept();
        return;
    }
    QWidget::keyPressEvent(aEvent);
}

void TimeLineEditorWidget::keyReleaseEvent(QKeyEvent* aEvent) {
    if (aEvent->key() == Qt::Key_Space) {
        mSpacePressed = false;
        aEvent->accept();
        return;
    }
    QWidget::keyReleaseEvent(aEvent);
}

void TimeLineEditorWidget::setOnionSkinFlag(bool aPrevious, int aFrame) {
    const int frameCount = mEditor->maxFrame() + 1;
    if (frameCount <= 0)
        return;

    const int frame = qBound(0, aFrame, frameCount - 1);
    const int currentFrame = mEditor->currentFrame().get();
    mOnionSkinSettings.enabled = true;
    mOnionSkinSettings.mode = OnionSkinMode::Fixed;
    if (aPrevious) {
        mOnionSkinSettings.fixedPreviousFrame = frame;
        if (mOnionSkinSettings.fixedNextFrame < 0) {
            mOnionSkinSettings.fixedNextFrame = (currentFrame + 1) % frameCount;
        }
    } else {
        mOnionSkinSettings.fixedNextFrame = frame;
        if (mOnionSkinSettings.fixedPreviousFrame < 0) {
            mOnionSkinSettings.fixedPreviousFrame = (currentFrame + frameCount - 1) % frameCount;
        }
    }
    update();
    onOnionSkinSettingsChanged(mOnionSkinSettings);
}

void TimeLineEditorWidget::setTimeLineBoundary(bool aStart, int aFrame) {
    const int frame = qBound(0, aFrame, qMax(0, mEditor->maxFrame()));
    if (aStart) {
        mTimeLineBoundarySettings.startFrame = frame;
        mTimeLineBoundarySettings.hasStart = true;
        if (mTimeLineBoundarySettings.hasEnd && frame > mTimeLineBoundarySettings.endFrame) {
            qSwap(mTimeLineBoundarySettings.startFrame, mTimeLineBoundarySettings.endFrame);
        }
    } else {
        mTimeLineBoundarySettings.endFrame = frame;
        mTimeLineBoundarySettings.hasEnd = true;
        if (mTimeLineBoundarySettings.hasStart && frame < mTimeLineBoundarySettings.startFrame) {
            qSwap(mTimeLineBoundarySettings.startFrame, mTimeLineBoundarySettings.endFrame);
        }
    }
    update();
    onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
}

void TimeLineEditorWidget::resetTimeLineBoundaries() {
    mTimeLineBoundarySettings.hasStart = false;
    mTimeLineBoundarySettings.hasEnd = false;
    update();
    onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
}

int TimeLineEditorWidget::timeRulerTop() const {
    return mCamera ? -static_cast<int>(mCamera->leftTopPos().y()) : 0;
}

bool TimeLineEditorWidget::isInTimeRuler(const QPoint& aPos) const {
    const int top = timeRulerTop();
    return aPos.y() >= top && aPos.y() < top + ctrl::TimeLineEditor::kTimeRulerHeight;
}

void TimeLineEditorWidget::onTimeLineModified(core::TimeLineEvent&, bool) {
    if (!mOnPasting) {
        mCopyTargets = core::TimeLineEvent();
    }
    mEditor->updateKey();
    this->update();
}

void TimeLineEditorWidget::onTreeRestructured(core::ObjectTreeEvent&, bool) { mCopyTargets = core::TimeLineEvent(); }

void TimeLineEditorWidget::onProjectAttributeModified(core::ProjectEvent&, bool) {
    mCopyTargets = core::TimeLineEvent();
}

void TimeLineEditorWidget::onContextMenuRequested(const QPoint& aPos) {
    QMenu menu(this);
    if (isInTimeRuler(aPos) && mProject) {
        const int frame = mEditor->pixelToFrame(aPos.x());

        auto* playMode = menu.addMenu(tr("Play mode"));
        auto* playModeGroup = new QActionGroup(playMode);
        playModeGroup->setExclusive(true);
        auto* playAll = playMode->addAction(tr("All Timeline"));
        auto* playBoundaries = playMode->addAction(tr("Boundaries"));
        playAll->setCheckable(true);
        playBoundaries->setCheckable(true);
        playAll->setChecked(mTimeLineBoundarySettings.playbackMode == TimeLinePlaybackMode::AllTimeline);
        playBoundaries->setChecked(mTimeLineBoundarySettings.playbackMode == TimeLinePlaybackMode::Boundaries);
        playModeGroup->addAction(playAll);
        playModeGroup->addAction(playBoundaries);
        connect(playAll, &QAction::triggered, this, [this]() {
            mTimeLineBoundarySettings.playbackMode = TimeLinePlaybackMode::AllTimeline;
            onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
        });
        connect(playBoundaries, &QAction::triggered, this, [this]() {
            mTimeLineBoundarySettings.playbackMode = TimeLinePlaybackMode::Boundaries;
            onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
        });

        auto* navigationMode = menu.addMenu(tr("Navigation mode"));
        auto* navigationModeGroup = new QActionGroup(navigationMode);
        navigationModeGroup->setExclusive(true);
        auto* navigationAll = navigationMode->addAction(tr("All Timeline"));
        auto* navigationBoundaries = navigationMode->addAction(tr("Boundaries"));
        navigationAll->setCheckable(true);
        navigationBoundaries->setCheckable(true);
        navigationAll->setChecked(mTimeLineBoundarySettings.navigationMode == TimeLineNavigationMode::AllTimeline);
        navigationBoundaries->setChecked(mTimeLineBoundarySettings.navigationMode == TimeLineNavigationMode::Boundaries);
        navigationModeGroup->addAction(navigationAll);
        navigationModeGroup->addAction(navigationBoundaries);
        connect(navigationAll, &QAction::triggered, this, [this]() {
            mTimeLineBoundarySettings.navigationMode = TimeLineNavigationMode::AllTimeline;
            onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
        });
        connect(navigationBoundaries, &QAction::triggered, this, [this]() {
            mTimeLineBoundarySettings.navigationMode = TimeLineNavigationMode::Boundaries;
            onTimeLineBoundarySettingsChanged(mTimeLineBoundarySettings);
        });

        menu.addSeparator();
        QAction* setStart = menu.addAction(tr("Set as start"));
        QAction* setEnd = menu.addAction(tr("Set as end"));
        connect(setStart, &QAction::triggered, this, [this, frame]() { setTimeLineBoundary(true, frame); });
        connect(setEnd, &QAction::triggered, this, [this, frame]() { setTimeLineBoundary(false, frame); });
        QAction* resetBoundaries = menu.addAction(tr("Reset Boundaries"));
        connect(resetBoundaries, &QAction::triggered, this, [this]() { resetTimeLineBoundaries(); });

        menu.addSeparator();
        QAction* setFlagA = menu.addAction(tr("Set flag A"));
        QAction* setFlagB = menu.addAction(tr("Set flag B"));
        connect(setFlagA, &QAction::triggered, this, [this, frame]() { setOnionSkinFlag(true, frame); });
        connect(setFlagB, &QAction::triggered, this, [this, frame]() { setOnionSkinFlag(false, frame); });

        menu.addSeparator();
        QAction* onionskin = menu.addAction(tr("Onionskin"));
        onionskin->setCheckable(true);
        onionskin->setChecked(mOnionSkinSettings.enabled);
        connect(onionskin, &QAction::toggled, this, [this](bool aEnabled) {
            mOnionSkinSettings.enabled = aEnabled;
            update();
            onOnionSkinSettingsChanged(mOnionSkinSettings);
        });
        QAction* setOnionskin = menu.addAction(tr("Set Onionskin"));
        connect(setOnionskin, &QAction::triggered, this, [this]() { onOnionSkinSetupRequested(); });

        menu.exec(this->mapToGlobal(aPos));
        return;
    }

    mTargets = core::TimeLineEvent();
    if (mEditor->checkContactWithKeyFocus(mTargets, aPos)) {
        menu.addAction(mCopyKey);
        menu.addAction(mCopyToClipboard);
        menu.addSeparator();
        menu.addMenu(mSelectEasing);
        menu.addMenu(mSelectRange);
        menu.addSeparator();
        menu.addAction(mDeleteKey);
    } else {
        mPastePos = aPos;
        mPasteKey->setEnabled(mCopyTargets.hasAnyTargets());
        menu.addAction(mPasteKey);
    }
    menu.exec(this->mapToGlobal(aPos));
    this->update();
}

// Type, frame, easing type, easing range, easing weight.
void addVecToJson(QJsonObject* json, QString title, QVector2D vec) {
    json->insert(title + "X", vec.x());
    json->insert(title + "Y", vec.y());
}

// Tf means Type & Frame in case you're wondering.
void addTfToObj(QJsonObject* json, int keyType, core::TimeKey* timeKey) {
    json->insert("Type", core::TimeLine::getTimeKeyName((core::TimeKeyType)keyType));
    json->insert("Frame", timeKey->frame());
}
template<typename keyData>
void addStandardToObj(QJsonObject* json, keyData data, int keyType, core::TimeKey* timeKey) {
    addTfToObj(json, keyType, timeKey);
    json->insert("eType", util::Easing::getTypeName(data.easing().type));
    json->insert("eRange", util::Easing::getRangeName(data.easing().range));
    json->insert("eWeight", data.easing().weight);
}

QJsonObject getKeyTypeSerialized(int keyType, core::TimeKey* timeKey, core::ObjectNode* node) {
    switch (keyType) {
    // General data for all keys: Type, Frame and Easing {type, range & weight}
    case core::TimeKeyType_Move: {
        core::MoveKey::Data data = ((const core::MoveKey*)timeKey)->data();
        // Data types: pos(Vec2D), centroid(Vec2D), spline(int) //
        QJsonObject move;
        addStandardToObj(&move, data, keyType, timeKey);
        addVecToJson(&move, "Pos", data.pos());
        addVecToJson(&move, "Centre", data.centroid());
        move["Spline"] = core::MoveKey::getSplineName(data.spline());
        return move;
    }
    case core::TimeKeyType_Rotate: {
        auto data = ((const core::RotateKey*)timeKey)->data();
        // Data types: Rotate (float) //
        QJsonObject rotate;
        addStandardToObj(&rotate, data, keyType, timeKey);
        rotate["Rotate"] = data.rotate();
        return rotate;
    } break;
    case core::TimeKeyType_Scale: {
        auto data = ((const core::ScaleKey*)timeKey)->data();
        // Data types: Scale (vec2d) //
        QJsonObject scale;
        addStandardToObj(&scale, data, keyType, timeKey);
        addVecToJson(&scale, "Scale", data.scale());
        return scale;
    }
    case core::TimeKeyType_Depth: {
        auto data = ((const core::DepthKey*)timeKey)->data();
        // Data types: Depth (float) //
        QJsonObject depth;
        addStandardToObj(&depth, data, keyType, timeKey);
        depth["Depth"] = data.depth();
        return depth;
    }
    case core::TimeKeyType_Opa: {
        auto data = ((const core::OpaKey*)timeKey)->data();
        // Data types: Opacity (float) //
        QJsonObject opa;
        addStandardToObj(&opa, data, keyType, timeKey);
        opa["Opacity"] = data.opacity();
        return opa;
    }
    case core::TimeKeyType_Bone: {
        auto data = ((const core::BoneKey*)timeKey)->data();
        /* Data types:
        LocalPos(vec2d), LocalAngle(float), Range(vec2d * 2),
        ---
        Shape[Valid(bool), SegmentStart(vec2d), SegmentDir(vec2d), Unit(vec2d),
        DirAngle(float), Length(float), Radius (vec2d * 2), RootBendAngle(float *2),
        TailBendAngle(float * 2), Bounding(vec2d), Polygon{PolyCount(int), Vertices(vec2d)}],
        ---
        WorldPos(vec2d), WorldAngle(float), Rotate(float),
        Children(Bones with same data type as previously described minus children of their own)
        */
        QJsonObject bones;
        addTfToObj(&bones, keyType, timeKey);
        QJsonArray boneArray;
        for (auto bone : data.topBones()) {
            QJsonObject topBone;
            topBone["Bone"] = bone->serializeToJson(false);
            boneArray.append(topBone);
        }
        bones["Bones"] = boneArray;
        return bones;
    }
    case core::TimeKeyType_Pose: {
        auto data = ((const core::PoseKey*)timeKey)->data();
        // Data types: Same as the bone key.
        QJsonObject pose;
        addTfToObj(&pose, keyType, timeKey);
        QJsonArray boneArray;
        for (auto bone : data.topBones()) {
            QJsonObject topBone;
            topBone["Bone"] = bone->serializeToJson(false);
            boneArray.append(topBone);
        }
        pose["Poses"] = boneArray;
        return pose;
    }
    case core::TimeKeyType_Mesh: {
        auto data = ((const core::MeshKey*)timeKey)->data();
        // Data for MeshKey: Origin Offset (vec2d), Vertex count (int), Vertices (vec2d), Edge count (int),
        // Edges (ints), Face count (int), Faces (ints)
        QJsonObject mesh;
        addTfToObj(&mesh, keyType, timeKey);
        mesh["Mesh"] = data.serializeToJson();
        return mesh;
    } break;
    case core::TimeKeyType_FFD: {
        auto data = ((const core::FFDKey*)timeKey)->data();
        // Data for FFDKey: Vertex count (int), Vertex positions (vec3)
        QJsonObject ffd;
        addStandardToObj(&ffd, data, keyType, timeKey);
        ffd["FFD"] = ((const core::FFDKey*)timeKey)->serializeToJson();
        // ⚠ IF THE IMAGE'S GRIDMESH DOESN'T MATCH THE TARGET'S THE DEFORMATION WON'T OCCUR ⚠ //
        /* We need the cell size to keep consistency with the vertex data, as the same image will
        always generate the same mesh for any given cell size, we also need to check if there is an
        image key close to our target to get the correct cellsize for the image being deformed. */
        if (node->timeLine()->map(core::TimeKeyType_Image).size() != 0) {
            int dataFrame = timeKey->frame();
            int closest = 0;
            int index = 0;
            for (auto nodeM : node->timeLine()->map(core::TimeKeyType_Image)) {
                if (nodeM->frame() == dataFrame || nodeM->frame() - dataFrame <= closest - dataFrame) {
                    closest = index;
                }
                index++;
            }
            ffd["cellSize"] = ((const core::ImageKey*)node->timeLine()->timeKey(core::TimeKeyType_Image, closest))
                                  ->data()
                                  .gridMesh()
                                  .cellSize();
        } else {
            ffd["cellSize"] = node->timeLine()->current().areaImageKey()->data().gridMesh().cellSize();
        }
        return ffd;
    }
    case core::TimeKeyType_Image: {
        auto data = ((const core::ImageKey*)timeKey)->data();
        /* Data for ImageKey: Identifier(QString), BlendMode(QString), Offset(vec2d), GridMesh[Size(qsize),
        OriginOffset(vec2d), CellPx(int), IndexCount(int), Indices(uint32 * indexcount),
        VertexCount(int), Positions(vec3d), Offsets(vec3d), TexCoords(vec2d), Normals (vec3d),
        ConnectSize(size_t), XCMemSize(uint64), XCMemData (char*)]
        ---
        Regarding the correct identification of image resources, it is entirely possible for this method as currently
        implemented to not get the correct image because there is more than one resource with the same identifier.
        If this happens to you all I can say is git gud lmao.
        */
        QJsonObject img;
        addStandardToObj(&img, data, keyType, timeKey);
        img["Image"] = ((const core::ImageKey*)timeKey)->serializeToJson();
        // qDebug() << QJsonDocument(img).toJson(QJsonDocument::Indented).toStdString().c_str();
        return img;
    } break;
    case core::TimeKeyType_HSV: {
        auto data = ((const core::HSVKey*)timeKey)->data();
        // Data types: HSV (List<int>) //
        QJsonObject hsv;
        addStandardToObj(&hsv, data, keyType, timeKey);
        hsv["Hue"] = data.hsv()[0];
        hsv["Saturation"] = data.hsv()[1];
        hsv["Value"] = data.hsv()[2];
        hsv["Absolute"] = data.hsv()[3];
        return hsv;
    }
    }
    // Returns empty object if no case is found
    return QJsonObject();
}

void TimeLineEditorWidget::onCopyKeyTriggered(bool) {
    mCopyTargets = mTargets;
    QSettings settings;
    auto cbCopy = settings.value("generalsettings/keys/autocb");
    bool copyToCb = cbCopy.isValid() ? cbCopy.toBool() : true;
    if (copyToCb) {
        onCopyCBTriggered(true);
    }
}

void TimeLineEditorWidget::onCopyCBTriggered(bool) {
    if (!mCopyTargets.hasAnyTargets()) {
        mCopyTargets = mTargets;
    }
    QJsonObject targets;
    QJsonArray keys;
    targets["TargetsSize"] = mCopyTargets.targets().size();
    for (auto cTarget : mCopyTargets.targets()) {
        core::TimeKeyType keyType = cTarget.pos.key()->type();
        core::TimeKey* timeKey = cTarget.node->timeLine()->timeKey(keyType, cTarget.pos.key()->frame());
        keys.append(getKeyTypeSerialized(keyType, timeKey, cTarget.node));
    }
    targets["Keys"] = keys;
    // There be IO dragons here
    // qDebug() << QJsonDocument(targets).toJson(QJsonDocument::Indented).toStdString().c_str();
    QClipboard* cb = QGuiApplication::clipboard();
    cb->setText(QJsonDocument(targets).toJson(QJsonDocument::Indented).toStdString().c_str());
}

void TimeLineEditorWidget::onPasteKeyTriggered(bool) {
    mOnPasting = true;
    if (!mEditor->pasteCopiedKeys(mCopyTargets, mPastePos)) {
        QMessageBox::warning(nullptr, tr("Operation Error"), tr("Failed to paste keys."));
    }
    mOnPasting = false;
}

// It's called easingType but it can also be Range depending on the function that calls it
void assignEasing(const util::LinkPointer<core::Project>& mProject, int easingType,
    const core::TimeLineEvent::Target* target, const core::TimeKey* key, int frame, bool assignEasing){
    XC_PTR_ASSERT(key);
    switch(key->type()) {
    case core::TimeKeyType_Move: {
        auto newData =  dynamic_cast<const core::MoveKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignMoveKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    case core::TimeKeyType_Rotate: {
        auto newData =  dynamic_cast<const core::RotateKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignRotateKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    case core::TimeKeyType_Scale:{
        auto newData =  dynamic_cast<const core::ScaleKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignScaleKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    case core::TimeKeyType_Depth:{
        auto newData =  dynamic_cast<const core::DepthKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignDepthKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    case core::TimeKeyType_Opa:{
        auto newData =  dynamic_cast<const core::OpaKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignOpaKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    case core::TimeKeyType_Pose:{
        auto newData =  dynamic_cast<const core::PoseKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignPoseKeyEasing(*mProject, *target->node, frame, newData.easing());
    }
        break;
    case core::TimeKeyType_FFD: {
        auto newData =  dynamic_cast<const core::FFDKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignFFDKeyEasing(*mProject, *target->node, frame, newData.easing());
    }
        break;
    case core::TimeKeyType_HSV:{
        auto newData =  dynamic_cast<const core::HSVKey*>(key)->data();
        if(assignEasing) { newData.easing().type = static_cast<util::Easing::Type>(easingType); }
        else { newData.easing().range = static_cast<util::Easing::Range>(easingType); }
        ctrl::TimeLineUtil::assignHSVKeyData(*mProject, *target->node, frame, newData);
    }
        break;
    default:
        qDebug("You somehow tried to modify an unsupported key, you absolute fool!");
    }
}

void TimeLineEditorWidget::onSelectEasingTriggered(int easingType) {
    for(auto target: mTargets.targets()) {
        auto type = target.pos.key()->type();
        if(type != core::TimeKeyType_Bone && type != core::TimeKeyType_Mesh && type != core::TimeKeyType_Image){
            int frame = target.pos.key()->frame();
            auto key = target.pos.line()->timeKey(target.pos.key()->type(), frame);
            assignEasing(mProject, easingType, &target, key, frame, true);
        }
    }
}
void TimeLineEditorWidget::onSelectRangeTriggered(int rangeType) {
    for(auto target: mTargets.targets()) {
        auto type = target.pos.key()->type();
        if(type != core::TimeKeyType_Bone && type != core::TimeKeyType_Mesh && type != core::TimeKeyType_Image){
            int frame = target.pos.key()->frame();
            auto key = target.pos.line()->timeKey(target.pos.key()->type(), frame);
            assignEasing(mProject, rangeType, &target, key, frame, false);
        }
    }
}

void TimeLineEditorWidget::onDeleteKeyTriggered(bool) { mEditor->deleteCheckedKeys(mTargets); }

QColor TimeLineEditorWidget::headerContentColor() const { return mTimelineTheme.headerContentColor(); }

void TimeLineEditorWidget::setHeaderContentColor(const QColor& headerContentColor) {
    mTimelineTheme.setHeaderContentColor(headerContentColor);
}

QColor TimeLineEditorWidget::headerBackgroundColor() const { return mTimelineTheme.headerBackgroundColor(); }

void TimeLineEditorWidget::setHeaderBackgroundColor(const QColor& headerBackgroundColor) {
    mTimelineTheme.setHeaderBackgroundColor(headerBackgroundColor);
}

QColor TimeLineEditorWidget::trackColor() const { return mTimelineTheme.trackColor(); }

void TimeLineEditorWidget::setTrackColor(const QColor& trackColor) { mTimelineTheme.setTrackColor(trackColor); }

QColor TimeLineEditorWidget::trackTextColor() const { return mTimelineTheme.trackTextColor(); }

void TimeLineEditorWidget::setTrackTextColor(const QColor& trackTextColor) {
    mTimelineTheme.setTrackTextColor(trackTextColor);
}

QColor TimeLineEditorWidget::trackEdgeColor() const { return mTimelineTheme.trackEdgeColor(); }

void TimeLineEditorWidget::setTrackEdgeColor(const QColor& trackEdgeColor) {
    mTimelineTheme.setTrackEdgeColor(trackEdgeColor);
}

QColor TimeLineEditorWidget::trackSelectColor() const { return mTimelineTheme.trackSelectColor(); }

void TimeLineEditorWidget::setTrackSelectColor(const QColor& trackSelectColor) {
    mTimelineTheme.setTrackSelectColor(trackSelectColor);
}

QColor TimeLineEditorWidget::trackSeperatorColor() const { return mTimelineTheme.trackSeperatorColor(); }

void TimeLineEditorWidget::setTrackSeperatorColor(const QColor& trackSeperatorColor) {
    mTimelineTheme.setTrackSeperatorColor(trackSeperatorColor);
}


} // namespace gui
