#ifndef GUI_TIMELINEINNERWIDGET_H
#define GUI_TIMELINEINNERWIDGET_H

#include <QWidget>
#include <QAction>
#include <QTreeWidgetItem>
#include <QMouseEvent>
#include "core/TimeLineEvent.h"
#include "ctrl/TimeLineEditor.h"
#include "gui/ViaPoint.h"
#include "gui/GUIResources.h"
#include "gui/MainViewSetting.h"
#include "KeyCommandMap.h"

class QPainter;
class QKeyEvent;

namespace gui {

class TimeCursor: public QWidget {
    Q_OBJECT

    Q_PROPERTY(QColor bodyColor READ bodyColor WRITE setBodyColor DESIGNABLE true)
    Q_PROPERTY(QColor edgeColor READ edgeColor WRITE setEdgeColor DESIGNABLE true)
public:
    TimeCursor(QWidget* aParent);
    void setCursorPos(const QPoint& aPos, int aHeight);
    virtual void paintEvent(QPaintEvent* aEvent);

    QColor bodyColor() const;
    void setBodyColor(const QColor& bodyColor);

    QColor edgeColor() const;
    void setEdgeColor(const QColor& edgeColor);

private:
    QColor mBodyColor;
    QColor mEdgeColor;
};

class TimeLineEditorWidget: public QWidget {
    Q_OBJECT

    // Properties introduced to let users theme the custom rendered parts of the widget.
    // Qt's stylesheet support for custom rendering is applied per widget via properties.
    Q_PROPERTY(QColor headerContentColor READ headerContentColor WRITE setHeaderContentColor DESIGNABLE true)
    Q_PROPERTY(QColor headerBackgroundColor READ headerBackgroundColor WRITE setHeaderBackgroundColor DESIGNABLE true)

    Q_PROPERTY(QColor trackColor READ trackColor WRITE setTrackColor DESIGNABLE true)
    Q_PROPERTY(QColor trackEdgeColor READ trackEdgeColor WRITE setTrackEdgeColor DESIGNABLE true)
    Q_PROPERTY(QColor trackTextColor READ trackTextColor WRITE setTrackTextColor DESIGNABLE true)
    Q_PROPERTY(QColor trackSelectColor READ trackSelectColor WRITE setTrackSelectColor DESIGNABLE true)
    Q_PROPERTY(QColor trackSeperatorColor READ trackSeperatorColor WRITE setTrackSeperatorColor DESIGNABLE true)

public:
    TimeLineEditorWidget(ViaPoint& aViaPoint, QWidget* aParent);

    void setProject(core::Project* aProject);
    void setFrame(core::Frame aFrame);
    void setOnionSkinSettings(const OnionSkinSettings& aSettings);
    void setTimeLineBoundarySettings(const TimeLineBoundarySettings& aSettings);

    void updateCamera(const core::CameraInfo& aCamera);
    void updateLines(QTreeWidgetItem* aTopNode);
    void updateLineSelection(core::ObjectNode* aRepresent);
    bool updateCursor(const core::AbstractCursor& aCursor);
    util::Signaler<void(const OnionSkinSettings&)> onOnionSkinSettingsChanged;
    util::Signaler<void(const TimeLineBoundarySettings&)> onTimeLineBoundarySettingsChanged;
    util::Signaler<void()> onOnionSkinSetupRequested;
    util::Signaler<void(const QPoint&)> onPanRequested;
    void updateWheel(QWheelEvent* aEvent);
    void updateZoom(int aDelta, bool aInvertScaling = false);
    void updateProjectAttribute();
    void updateTheme(theme::Theme&);

    QSize getEditorSize() const;

    core::Frame currentFrame() const;
    int maxFrame() const;
    int zoomValue() const;
    void setZoomValue(int aValue);

    QColor headerContentColor() const;
    void setHeaderContentColor(const QColor& headerContentColor);

    QColor headerBackgroundColor() const;
    void setHeaderBackgroundColor(const QColor& headerBackgroundColor);

    QColor trackColor() const;
    void setTrackColor(const QColor& trackColor);

    QColor trackEdgeColor() const;
    void setTrackEdgeColor(const QColor& trackEdgeColor);

    QColor trackTextColor() const;
    void setTrackTextColor(const QColor& trackTextColor);

    QColor trackSelectColor() const;
    void setTrackSelectColor(const QColor& trackSelectColor);

    QColor trackSeperatorColor() const;
    void setTrackSeperatorColor(const QColor& trackSeperatorColor);


private:
    void updateTimeCursorPos();
    void drawOnionSkinMarkers(QPainter& aPainter) const;
    void drawTimeLineBoundaries(QPainter& aPainter) const;
    void setOnionSkinFlag(bool aPrevious, int aFrame);
    void setTimeLineBoundary(bool aStart, int aFrame);
    void resetTimeLineBoundaries();
    int timeRulerTop() const;
    bool isInTimeRuler(const QPoint& aPos) const;
    void updateSize();
    void updateLinesRecursive(QTreeWidgetItem* aItem);
    virtual void paintEvent(QPaintEvent* aEvent);
    virtual void mousePressEvent(QMouseEvent* aEvent);
    virtual void mouseMoveEvent(QMouseEvent* aEvent);
    virtual void mouseReleaseEvent(QMouseEvent* aEvent);
    virtual void enterEvent(QEvent* aEvent);
    virtual void focusOutEvent(QFocusEvent* aEvent);
    virtual void keyPressEvent(QKeyEvent* aEvent);
    virtual void keyReleaseEvent(QKeyEvent* aEvent);
    void onTimeLineModified(core::TimeLineEvent& aEvent, bool aUndo);
    void onTreeRestructured(core::ObjectTreeEvent& aEvent, bool aUndo);
    void onProjectAttributeModified(core::ProjectEvent& aEvent, bool aUndo);
    void onContextMenuRequested(const QPoint& aPos);
    void onCopyKeyTriggered(bool);
    void onCopyCBTriggered(bool);
    void onPasteKeyTriggered(bool);
    void onDeleteKeyTriggered(bool);
    void onSelectEasingTriggered(int easingType);
    void onSelectRangeTriggered(int rangeType);

    ViaPoint& mViaPoint;
    util::LinkPointer<core::Project> mProject;
    util::SlotId mTimeLineSlot;
    util::SlotId mTreeRestructSlot;
    util::SlotId mProjectAttrSlot;
    QScopedPointer<ctrl::TimeLineEditor> mEditor;
    const core::CameraInfo* mCamera;
    TimeCursor mTimeCursor;

    //@todo Implement deserializer to put timeevent data into a bytebuffer or plain text

    KeyCommandMap& mKeyCommandMap;
    QAction* mCopyKey;
    QAction* mCopyToClipboard;
    QAction* mPasteKey;
    QAction* mPasteFromClipboard;
    QAction* mDeleteKey;
    QMenu* mSelectEasing;
    QMenu* mSelectRange;
    core::TimeLineEvent mTargets;
    core::TimeLineEvent mCopyTargets;
    QPoint mPastePos;
    bool mOnPasting;

    theme::TimeLine mTimelineTheme;
    OnionSkinSettings mOnionSkinSettings;
    TimeLineBoundarySettings mTimeLineBoundarySettings;
    bool mDraggingFixedFlag;
    bool mDraggingPreviousFlag;
    bool mPanningTimeline;
    bool mSpacePressed;
    QPoint mLastPanPos;
};

} // namespace gui

#endif // GUI_TIMELINEINNERWIDGET_H
