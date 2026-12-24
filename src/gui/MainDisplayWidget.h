#ifndef GUI_MAINDISPLAYWIDGET_H
#define GUI_MAINDISPLAYWIDGET_H

#include <QOpenGLWidget>
#include <QOpenGLFramebufferObject>
#include <QScopedPointer>
#include <QTabBar>
#include <QReadWriteLock>
#include <QVector3D>
#include <QSlider>
#include <QtMath>
#include "util/LinkPointer.h"
#include "util/Signaler.h"
#include "gl/Global.h"
#include "gl/Root.h"
#include "gl/VertexArrayObject.h"
#include "gl/EasyTextureDrawer.h"
#include "gl/EasyShaderProgram.h"
#include "core/Project.h"
#include "core/AbstractCursor.h"
#include "core/TimeInfo.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "ctrl/Driver.h"
#include "ctrl/Painter.h"
#include "gui/MainViewSetting.h"
#include "gui/CanvasMover.h"
class QKeyEvent;
class QPainter;
class QEvent;
class QLabel;
class QToolButton;
class QWidget;
namespace gui {
class ProjectTabBar;
}
namespace gui {
class ViaPoint;
}

namespace gui {

class MainDisplayWidget: public QOpenGLWidget {
    Q_OBJECT
public:
    MainDisplayWidget(ViaPoint& aViaPoint, QWidget* aParent);
    ~MainDisplayWidget();

    void setProject(core::Project* aProject);
    void setDriver(ctrl::Driver* aDriver);
    void setProjectTabBar(ProjectTabBar* aTabBar);
    void updateRender();
    void resetCamera();

    QReadWriteLock& renderingLock() { return mRenderingLock; }
    const QReadWriteLock& renderingLock() const { return mRenderingLock; }


    // boostlike signals
public:
    void onVisualUpdated();
    void onToolChanged(ctrl::ToolType);
    void onFinalizeTool(ctrl::ToolType);
    void onViewSettingChanged(const MainViewSetting&);
    void onProjectAttributeUpdated();
    util::Signaler<void(int)> onFFDBrushRadiusAdjust;
    util::Signaler<void(core::ObjectNode*)> onLayerSelectionRequested;

private:
    class GLContextAccessor: public gl::ContextAccessor {
        MainDisplayWidget* mOwner;

    public:
        GLContextAccessor(MainDisplayWidget* aOwner): mOwner(aOwner) {}
        virtual void makeCurrent() { mOwner->makeCurrent(); }
        virtual void doneCurrent() { mOwner->doneCurrent(); }
    };

    // from QOpenGLWidget
    virtual void initializeGL();
    virtual void paintGL();
    virtual void paintEvent(QPaintEvent* event);
    virtual void resizeGL(int w, int h);
    virtual void mouseMoveEvent(QMouseEvent* event);
    virtual void mousePressEvent(QMouseEvent* event);
    virtual void mouseReleaseEvent(QMouseEvent* event);
    virtual void wheelEvent(QWheelEvent* event);
    virtual void tabletEvent(QTabletEvent* event);
    virtual bool eventFilter(QObject* aObject, QEvent* aEvent);

    void updateCursor();
    void updateLayerHover();
    void updateZoomSlider();
    void updateZoomSliderGeometry();
    void updatePanNavigatorGeometry();
    void showPanNavigator();
    void hidePanNavigator();
    void setZoomFromSlider(int aScaleIndex);
    void clearFramebuffer(QOpenGLFramebufferObject& aFramebuffer, bool aTransparent);
    void renderScene(
        const core::TimeInfo& aTime, QOpenGLFramebufferObject& aFramebuffer, bool aShowLayerMesh,
        core::ObjectNode* aRenderRoot = nullptr, bool aUseWorkingCache = false
    );
    void drawOnionSkinTexture(GLuint aTexture, const QColor& aTint, float aOpacity);
    void compositeOnionSkinTexture(
        QOpenGLFramebufferObject& aTarget, GLuint aSourceTexture, GLuint aDestinationTexture,
        const QColor& aTint, float aOpacity, OnionSkinBlendMode aBlendMode
    );
    void ensureOnionFramebuffer();
    void ensureOnionCompositeFramebuffer();
    void ensureCurrentFrameFramebuffer();
    QSize deviceSize() const { return this->size() * mDevicePixelRatio; }

    ViaPoint& mViaPoint;
    gl::DeviceInfo mGLDeviceInfo;
    util::LinkPointer<core::Project> mProject;
    gl::Root mGLRoot;
    GLContextAccessor mGLContextAccessor;
    QScopedPointer<gl::VertexArrayObject> mDefaultVAO;
    QScopedPointer<QOpenGLFramebufferObject> mFramebuffer;
    QScopedPointer<QOpenGLFramebufferObject> mOnionFramebuffer;
    QScopedPointer<QOpenGLFramebufferObject> mOnionCompositeFramebuffer;
    QScopedPointer<QOpenGLFramebufferObject> mCurrentFrameFramebuffer;
    QScopedPointer<gl::EasyShaderProgram> mOnionSkinShader;
    QScopedPointer<gl::EasyShaderProgram> mOnionBlendShader;
    QScopedPointer<core::ClippingFrame> mClippingFrame;
    QScopedPointer<core::DestinationTexturizer> mDestinationTexturizer;
    QScopedPointer<gl::EasyTextureDrawer> mTextureDrawer;
    QScopedPointer<ctrl::PainterHandle> mPainterHandle;
    QReadWriteLock mRenderingLock;
    core::RenderInfo* mRenderInfo;
    core::AbstractCursor mAbstractCursor;
    ctrl::Driver* mDriver;
    ProjectTabBar* mProjectTabBar;
    bool mUsingTablet;
    MainViewSetting mViewSetting;
    CanvasMover mCanvasMover;
    QSlider* mZoomSlider;
    QToolButton* mPanButton;
    QWidget* mPanNavigator;
    QLabel* mLayerHoverLabel;
    bool mLayerHoverActive;
    bool mLayerPickerCacheDirty;
    QPoint mLayerHoverPosition;
    QString mHoveredLayerName;
    bool mMovingCanvasByTool;
    bool mMovingCanvasByKey;
    bool mMovingCanvasByMiddleMouseButton;
    bool mIsAdjustingBrushRadius;
    bool mIsSuppressingBrushStroke;
    int mBrushRadiusDragRemainder;
    double mDevicePixelRatio;
};

} // namespace gui

#endif // GUI_MAINDISPLAYWIDGET_H
